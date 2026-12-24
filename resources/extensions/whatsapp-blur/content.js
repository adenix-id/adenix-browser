// WA Privacy Blur — Adenix Browser Built-in Extension Content Script
(function () {
    'use strict';

    if (window.__adenix_wablur_injected) return;
    window.__adenix_wablur_injected = true;

    const extApi = (typeof browser !== 'undefined' && browser.runtime) ? browser : chrome;

    const DEFAULT_OPTIONS = {
        blurMessages: true,
        blurPreviews: true,
        blurNames: true,
        blurPhotos: true,
        blurMedia: true,
        revealOnHover: true,
        blurLevel: 8
    };

    let options = { ...DEFAULT_OPTIONS };
    let sessionTempUnblur = false;

    function isHostProfileEnabled() {
        if (typeof window !== 'undefined' && typeof window.__ADENIX_WABLUR_ENABLED__ === 'boolean') {
            return window.__ADENIX_WABLUR_ENABLED__;
        }
        const root = document.documentElement;
        if (root && root.dataset && root.dataset.wablurProfileEnabled !== undefined) {
            return root.dataset.wablurProfileEnabled === 'true';
        }
        return false;
    }

    function snapLevel(val) {
        const n = Number(val) || 8;
        if (n <= 5) return '4';
        if (n <= 7) return '6';
        if (n <= 10) return '8';
        if (n <= 14) return '12';
        return '16';
    }

    function applyBlurAttributes() {
        const root = document.documentElement;
        if (!root) return;
        const active = isHostProfileEnabled() && !sessionTempUnblur;
        root.setAttribute('data-wablur-enabled', active ? 'true' : 'false');
        root.setAttribute('data-wablur-messages', options.blurMessages ? 'true' : 'false');
        root.setAttribute('data-wablur-previews', options.blurPreviews ? 'true' : 'false');
        root.setAttribute('data-wablur-names', options.blurNames ? 'true' : 'false');
        root.setAttribute('data-wablur-photos', options.blurPhotos ? 'true' : 'false');
        root.setAttribute('data-wablur-media', options.blurMedia ? 'true' : 'false');
        root.setAttribute('data-wablur-hover', options.revealOnHover ? 'true' : 'false');
        root.setAttribute('data-wablur-level', snapLevel(options.blurLevel));
    }

    // Load per-profile granular options from WebView2 extension storage
    if (extApi && extApi.storage && extApi.storage.local) {
        extApi.storage.local.get(DEFAULT_OPTIONS, (items) => {
            options = { ...DEFAULT_OPTIONS, ...(items || {}) };
            applyBlurAttributes();
        });

        extApi.storage.onChanged.addListener((changes, area) => {
            if (area !== 'local' || !changes) return;
            for (const key of Object.keys(DEFAULT_OPTIONS)) {
                if (changes[key] && changes[key].newValue !== undefined) {
                    options[key] = changes[key].newValue;
                }
            }
            applyBlurAttributes();
        });
    }

    // Sync immediately whenever Adenix Host toggles per-profile enable/disable
    window.addEventListener('adenix_wablur_changed', () => {
        sessionTempUnblur = false;
        applyBlurAttributes();
    });

    // Quick keyboard toggle (Alt+X) while browsing WhatsApp Web when enabled in profile
    document.addEventListener('keydown', (e) => {
        if (e.altKey && !e.ctrlKey && !e.shiftKey && (e.key === 'x' || e.key === 'X')) {
            if (isHostProfileEnabled()) {
                sessionTempUnblur = !sessionTempUnblur;
                applyBlurAttributes();
            }
        }
    });

    if (document.readyState === 'loading') {
        document.addEventListener('DOMContentLoaded', applyBlurAttributes, { once: true });
    }
    applyBlurAttributes();
})();
