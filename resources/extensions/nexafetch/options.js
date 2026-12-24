// NexaFetch — Extension Studio Options Controller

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

let settings = { ...DEFAULT_SETTINGS };
let saveTimer = null;

const el = {
    savePill: document.getElementById('save-pill'),
    topDot: document.getElementById('top-dot'),
    topConnText: document.getElementById('top-conn-text'),
    diagDesktop: document.getElementById('diag-desktop'),
    diagNative: document.getElementById('diag-native'),

    autoCapture: document.getElementById('opt-auto-capture'),
    extChips: document.getElementById('ext-chips'),
    extInput: document.getElementById('ext-input'),
    btnAddExt: document.getElementById('btn-add-ext'),
    btnPresetVideo: document.getElementById('btn-preset-video'),
    btnPresetArchive: document.getElementById('btn-preset-archive'),
    btnResetExt: document.getElementById('btn-reset-ext'),

    sizePreset: document.getElementById('opt-size-preset'),
    sizeCustom: document.getElementById('opt-size-custom'),
    bypassMod: document.getElementById('opt-bypass-mod'),
    ignoredUrls: document.getElementById('opt-ignored-urls'),
    sendCookies: document.getElementById('opt-send-cookies'),
    showBadge: document.getElementById('opt-show-badge'),
    ytSniffer: document.getElementById('opt-yt-sniffer'),
    contextMenu: document.getElementById('opt-context-menu'),
    addSilent: document.getElementById('opt-add-silent'),
    startSilent: document.getElementById('opt-start-silent'),
    port: document.getElementById('opt-port'),

    btnTestConn: document.getElementById('btn-test-conn'),
    btnExport: document.getElementById('btn-export-settings'),
    btnImport: document.getElementById('btn-import-settings'),
    importFile: document.getElementById('import-file-input'),
    btnResetAll: document.getElementById('btn-reset-all'),
};

function flashSaved() {
    if (!el.savePill) return;
    el.savePill.classList.add('visible');
    if (saveTimer) clearTimeout(saveTimer);
    saveTimer = setTimeout(() => el.savePill.classList.remove('visible'), 1600);
}

function saveSettings(patch) {
    settings = { ...settings, ...patch };
    extApi.storage.local.set(patch, () => {
        flashSaved();
    });
}

function normalizeExt(raw) {
    return String(raw || '')
        .trim()
        .toLowerCase()
        .replace(/^\.+/, '')
        .replace(/[^a-z0-9]/g, '');
}

function renderExtensionChips() {
    el.extChips.innerHTML = '';
    const list = Array.isArray(settings.captureExtensions) ? settings.captureExtensions : [];
    list.forEach((ext) => {
        const chip = document.createElement('span');
        chip.className = 'chip';

        const label = document.createElement('span');
        label.textContent = `.${ext}`;

        const rem = document.createElement('button');
        rem.type = 'button';
        rem.className = 'chip-remove';
        rem.title = `Remove .${ext}`;
        rem.innerHTML = '&times;';
        rem.addEventListener('click', () => {
            const next = list.filter((item) => item !== ext);
            saveSettings({ captureExtensions: next });
            renderExtensionChips();
        });

        chip.appendChild(label);
        chip.appendChild(rem);
        el.extChips.appendChild(chip);
    });
}

function addExtensionsFromString(raw) {
    const tokens = String(raw || '').split(/[\s,;]+/).map(normalizeExt).filter(Boolean);
    if (tokens.length === 0) return;
    const set = new Set(Array.isArray(settings.captureExtensions) ? settings.captureExtensions : []);
    tokens.forEach((t) => set.add(t));
    saveSettings({ captureExtensions: Array.from(set) });
    renderExtensionChips();
}

function syncSizeUI() {
    const val = Number(settings.minFileSizeKB || 0);
    const presets = ["0", "100", "512", "1024", "5120", "10240"];
    if (presets.includes(String(val))) {
        el.sizePreset.value = String(val);
        el.sizeCustom.disabled = true;
    } else {
        el.sizePreset.value = "custom";
        el.sizeCustom.disabled = false;
    }
    el.sizeCustom.value = String(val);
}

function renderAllUI() {
    el.autoCapture.checked = !!settings.autoCaptureLinks;
    renderExtensionChips();
    syncSizeUI();
    el.bypassMod.value = settings.bypassModifier || 'alt';
    el.ignoredUrls.value = (Array.isArray(settings.ignoredUrlPatterns) ? settings.ignoredUrlPatterns : []).join('\n');
    el.sendCookies.checked = !!settings.sendCookies;
    el.showBadge.checked = !!settings.showFloatingBadge;
    el.ytSniffer.checked = !!settings.enableYouTubeSniffer;
    el.contextMenu.checked = !!settings.addToContextMenu;
    el.addSilent.checked = !!settings.addSilently;
    el.startSilent.checked = !!settings.startSilently;
    el.startSilent.disabled = !settings.addSilently;
    el.port.value = String(settings.port || 41789);
}

function testConnection() {
    el.topConnText.textContent = "Testing...";
    el.diagDesktop.textContent = "Checking...";
    el.diagDesktop.className = "diag-val";
    el.diagNative.textContent = "Checking...";
    el.diagNative.className = "diag-val";

    extApi.runtime.sendMessage({ action: "ping" }, (resp) => {
        if (extApi.runtime.lastError || !resp) {
            el.topDot.className = "dot offline";
            el.topConnText.textContent = "Host Offline";
            el.diagDesktop.textContent = "Offline";
            el.diagDesktop.className = "diag-val err";
            el.diagNative.textContent = "Not Reachable";
            el.diagNative.className = "diag-val err";
            return;
        }

        if (resp.desktopOnline) {
            el.diagDesktop.textContent = `Connected (127.0.0.1:${resp.port || settings.port})`;
            el.diagDesktop.className = "diag-val ok";
        } else {
            el.diagDesktop.textContent = `Offline (Port ${resp.port || settings.port})`;
            el.diagDesktop.className = "diag-val warn";
        }

        if (resp.nativeOnline) {
            el.diagNative.textContent = "Registered & Reachable";
            el.diagNative.className = "diag-val ok";
        } else {
            el.diagNative.textContent = resp.nativeError ? `Unavailable (${resp.nativeError})` : "Not Installed / Blocked";
            el.diagNative.className = "diag-val warn";
        }

        if (resp.desktopOnline) {
            el.topDot.className = "dot online";
            el.topConnText.textContent = `Desktop Connected · :${resp.port || settings.port}`;
        } else if (resp.nativeOnline) {
            el.topDot.className = "dot native";
            el.topConnText.textContent = "Native Host Ready";
        } else {
            el.topDot.className = "dot offline";
            el.topConnText.textContent = "Not Connected";
        }
    });
}

// Event bindings
el.autoCapture.addEventListener('change', () => saveSettings({ autoCaptureLinks: el.autoCapture.checked }));
el.btnAddExt.addEventListener('click', () => {
    addExtensionsFromString(el.extInput.value);
    el.extInput.value = '';
});
el.extInput.addEventListener('keydown', (e) => {
    if (e.key === 'Enter' || e.key === ',') {
        e.preventDefault();
        addExtensionsFromString(el.extInput.value);
        el.extInput.value = '';
    }
});
el.btnPresetVideo.addEventListener('click', () => addExtensionsFromString('mp4 mkv webm avi mov flv ts m4v 3gp mpeg'));
el.btnPresetArchive.addEventListener('click', () => addExtensionsFromString('zip rar 7z tar gz bz2 xz iso zst'));
el.btnResetExt.addEventListener('click', () => {
    saveSettings({ captureExtensions: [...DEFAULT_SETTINGS.captureExtensions] });
    renderExtensionChips();
});

el.sizePreset.addEventListener('change', () => {
    if (el.sizePreset.value === 'custom') {
        el.sizeCustom.disabled = false;
        el.sizeCustom.focus();
    } else {
        const num = Math.max(0, parseInt(el.sizePreset.value, 10) || 0);
        el.sizeCustom.disabled = true;
        el.sizeCustom.value = String(num);
        saveSettings({ minFileSizeKB: num });
    }
});
el.sizeCustom.addEventListener('change', () => {
    const num = Math.max(0, parseInt(el.sizeCustom.value, 10) || 0);
    el.sizeCustom.value = String(num);
    saveSettings({ minFileSizeKB: num });
});

el.bypassMod.addEventListener('change', () => saveSettings({ bypassModifier: el.bypassMod.value }));

let ignoreTimer = null;
el.ignoredUrls.addEventListener('input', () => {
    if (ignoreTimer) clearTimeout(ignoreTimer);
    ignoreTimer = setTimeout(() => {
        const lines = el.ignoredUrls.value.split(/\r?\n/).map((s) => s.trim()).filter(Boolean);
        saveSettings({ ignoredUrlPatterns: lines });
    }, 300);
});

document.querySelectorAll('[data-add-ignore]').forEach((btn) => {
    btn.addEventListener('click', () => {
        const pat = btn.getAttribute('data-add-ignore');
        const lines = new Set(el.ignoredUrls.value.split(/\r?\n/).map((s) => s.trim()).filter(Boolean));
        lines.add(pat);
        const arr = Array.from(lines);
        el.ignoredUrls.value = arr.join('\n');
        saveSettings({ ignoredUrlPatterns: arr });
    });
});

el.sendCookies.addEventListener('change', () => saveSettings({ sendCookies: el.sendCookies.checked }));
el.showBadge.addEventListener('change', () => saveSettings({ showFloatingBadge: el.showBadge.checked }));
el.ytSniffer.addEventListener('change', () => saveSettings({ enableYouTubeSniffer: el.ytSniffer.checked }));
el.contextMenu.addEventListener('change', () => saveSettings({ addToContextMenu: el.contextMenu.checked }));
el.addSilent.addEventListener('change', () => {
    el.startSilent.disabled = !el.addSilent.checked;
    saveSettings({ addSilently: el.addSilent.checked });
});
el.startSilent.addEventListener('change', () => saveSettings({ startSilently: el.startSilent.checked }));

el.port.addEventListener('change', () => {
    let p = parseInt(el.port.value, 10);
    if (!Number.isFinite(p) || p < 1024 || p > 65535) p = 41789;
    el.port.value = String(p);
    saveSettings({ port: p });
    testConnection();
});

el.btnTestConn.addEventListener('click', testConnection);

el.btnExport.addEventListener('click', () => {
    const blob = new Blob([JSON.stringify(settings, null, 2)], { type: 'application/json' });
    const url = URL.createObjectURL(blob);
    const a = document.createElement('a');
    a.href = url;
    a.download = 'nexafetch-extension-settings.json';
    a.click();
    setTimeout(() => URL.revokeObjectURL(url), 1000);
});

el.btnImport.addEventListener('click', () => el.importFile.click());
el.importFile.addEventListener('change', (e) => {
    const file = e.target.files && e.target.files[0];
    if (!file) return;
    const reader = new FileReader();
    reader.onload = () => {
        try {
            const parsed = JSON.parse(String(reader.result || '{}'));
            const merged = { ...DEFAULT_SETTINGS, ...parsed };
            saveSettings(merged);
            renderAllUI();
            testConnection();
        } catch (err) {
            alert('Invalid JSON settings file: ' + err.message);
        }
    };
    reader.readAsText(file);
    el.importFile.value = '';
});

el.btnResetAll.addEventListener('click', () => {
    saveSettings({ ...DEFAULT_SETTINGS });
    renderAllUI();
    testConnection();
});

// Sidebar smooth jump
document.querySelectorAll('#sidebar-nav .nav-item').forEach((btn) => {
    btn.addEventListener('click', () => {
        document.querySelectorAll('#sidebar-nav .nav-item').forEach((b) => b.classList.remove('active'));
        btn.classList.add('active');
        const targetId = btn.getAttribute('data-target');
        document.getElementById(targetId)?.scrollIntoView({ behavior: 'smooth', block: 'start' });
    });
});

if (window.location.search.includes('embedded=1') || window.innerWidth <= 420) {
    document.body.classList.add('embedded-mode');
}
document.getElementById('btn-back-popup')?.addEventListener('click', () => {
    window.location.href = extApi.runtime.getURL('popup.html');
});

// Init
extApi.storage.local.get(DEFAULT_SETTINGS, (items) => {
    settings = { ...DEFAULT_SETTINGS, ...(items || {}) };
    renderAllUI();
    testConnection();
});
