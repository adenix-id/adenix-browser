// WA Privacy Blur — Extension Popup Controller
(function () {
    'use strict';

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
    let profileEnabled = false;
    let isIndo = true;

    const masterCard = document.getElementById('masterCard');
    const masterSwitch = document.getElementById('masterSwitch');
    const optionsCard = document.getElementById('optionsCard');
    const profilePill = document.getElementById('profilePill');
    const levelRange = document.getElementById('blurLevelRange');
    const levelBadge = document.getElementById('levelBadge');

    function applyLanguage(indo) {
        isIndo = !!indo;
        document.getElementById('masterTitle').textContent = isIndo ? 'Aktifkan di Profil Ini' : 'Enable in This Profile';
        document.getElementById('masterDesc').textContent = isIndo
            ? 'Sembunyikan konten WhatsApp Web khusus untuk profil ini.'
            : 'Hide sensitive WhatsApp Web content for this profile only.';
        document.getElementById('lblMsg').textContent = isIndo ? 'Blur Isi Pesan Chat' : 'Blur Chat Messages';
        document.getElementById('subMsg').textContent = isIndo ? 'Buramkan balon pesan, kutipan & suara' : 'Blur message bubbles, quotes & audio';
        document.getElementById('lblPrev').textContent = isIndo ? 'Blur Preview Daftar Chat' : 'Blur Chat List Previews';
        document.getElementById('subPrev').textContent = isIndo ? 'Buramkan cuplikan pesan terakhir di panel kiri' : 'Blur last message snippets in left list';
        document.getElementById('lblNames').textContent = isIndo ? 'Blur Nama Kontak & Grup' : 'Blur Contact & Group Names';
        document.getElementById('subNames').textContent = isIndo ? 'Buramkan nama pengirim & judul obrolan' : 'Blur sender names & chat titles';
        document.getElementById('lblPhotos').textContent = isIndo ? 'Blur Foto Profil' : 'Blur Profile Photos';
        document.getElementById('subPhotos').textContent = isIndo ? 'Buramkan avatar kontak & grup' : 'Blur contact & group avatars';
        document.getElementById('lblMedia').textContent = isIndo ? 'Blur Foto, Video & Stiker' : 'Blur Media & Stickers';
        document.getElementById('subMedia').textContent = isIndo ? 'Buramkan media dalam ruang obrolan' : 'Blur images, videos & stickers in chat';
        document.getElementById('lblHover').textContent = isIndo ? 'Intip Saat Kursor Diarahkan' : 'Reveal on Hover';
        document.getElementById('subHover').textContent = isIndo ? 'Tampilkan jelas sementara saat hover mouse' : 'Temporarily unblur when hovering cursor';
        document.getElementById('lblLevel').textContent = isIndo ? 'Tingkat Ketebalan Blur' : 'Blur Intensity';
        document.getElementById('footerTip').innerHTML = isIndo
            ? 'Pintasan cepat di WhatsApp Web: <kbd>Alt</kbd> + <kbd>X</kbd>'
            : 'Quick shortcut on WhatsApp Web: <kbd>Alt</kbd> + <kbd>X</kbd>';
    }

    function renderUi() {
        masterSwitch.classList.toggle('active', profileEnabled);
        masterSwitch.setAttribute('aria-checked', profileEnabled ? 'true' : 'false');
        masterCard.classList.toggle('on', profileEnabled);
        optionsCard.classList.toggle('disabled-dim', !profileEnabled);

        document.querySelectorAll('[data-opt]').forEach((el) => {
            const key = el.getAttribute('data-opt');
            el.classList.toggle('active', !!options[key]);
        });
        if (levelRange) levelRange.value = String(options.blurLevel || 8);
        if (levelBadge) levelBadge.textContent = (options.blurLevel || 8) + ' px';
    }

    function saveOptions(patch) {
        options = { ...options, ...patch };
        renderUi();
        if (extApi && extApi.storage && extApi.storage.local) {
            extApi.storage.local.set(patch);
        }
    }

    masterSwitch.addEventListener('click', () => {
        profileEnabled = !profileEnabled;
        renderUi();
        if (window.chrome && window.chrome.webview) {
            window.chrome.webview.postMessage(JSON.stringify({
                action: 'toggleWaBlur',
                enable: profileEnabled
            }));
        }
    });

    document.querySelectorAll('[data-opt]').forEach((el) => {
        el.addEventListener('click', () => {
            const key = el.getAttribute('data-opt');
            saveOptions({ [key]: !options[key] });
        });
    });

    if (levelRange) {
        levelRange.addEventListener('input', () => {
            saveOptions({ blurLevel: Number(levelRange.value) || 8 });
        });
    }

    // Called by Adenix Browser host when popup finishes loading
    window.syncWaBlurHostState = function (data) {
        if (!data) return;
        if (data.isDark === false) {
            document.documentElement.classList.add('light');
        } else {
            document.documentElement.classList.remove('light');
        }
        if (data.isIndo !== undefined) {
            applyLanguage(data.isIndo);
        }
        if (data.profileName) {
            profilePill.textContent = '👤 ' + data.profileName;
            profilePill.title = (isIndo ? 'Aktif untuk profil: ' : 'Configured for profile: ') + data.profileName;
        }
        if (data.enabled !== undefined) {
            profileEnabled = !!data.enabled;
        }
        renderUi();
    };

    if (extApi && extApi.storage && extApi.storage.local) {
        extApi.storage.local.get(DEFAULT_OPTIONS, (items) => {
            options = { ...DEFAULT_OPTIONS, ...(items || {}) };
            renderUi();
        });
    }

    renderUi();

    if (window.chrome && window.chrome.webview) {
        window.chrome.webview.postMessage(JSON.stringify({ action: 'getWaBlurState' }));
    }
})();
