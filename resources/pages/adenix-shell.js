(function () {
  'use strict';

  const SVGS = {
    settings: '<svg width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><circle cx="12" cy="12" r="3"/><path d="M19.4 15a1.65 1.65 0 0 0 .33 1.82l.06.06a2 2 0 1 1-2.83 2.83l-.06-.06a1.65 1.65 0 0 0-1.82-.33 1.65 1.65 0 0 0-1 1.51V21a2 2 0 1 1-4 0v-.09A1.65 1.65 0 0 0 9 19.4a1.65 1.65 0 0 0-1.82.33l-.06.06a2 2 0 1 1-2.83-2.83l.06-.06a1.65 1.65 0 0 0 .33-1.82 1.65 1.65 0 0 0-1.51-1H3a2 2 0 1 1 0-4h.09A1.65 1.65 0 0 0 4.6 9a1.65 1.65 0 0 0-.33-1.82l-.06-.06a2 2 0 1 1 2.83-2.83l.06.06a1.65 1.65 0 0 0 1.82.33H9a1.65 1.65 0 0 0 1-1.51V3a2 2 0 1 1 4 0v.09a1.65 1.65 0 0 0 1 1.51 1.65 1.65 0 0 0 1.82-.33l.06-.06a2 2 0 1 1 2.83 2.83l-.06.06a1.65 1.65 0 0 0-.33 1.82V9c.26.6.77 1.02 1.51 1H21a2 2 0 1 1 0 4h-.09a1.65 1.65 0 0 0-1.51 1z"/></svg>',
    profiles: '<svg width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><path d="M16 21v-2a4 4 0 0 0-4-4H6a4 4 0 0 0-4 4v2"/><circle cx="9" cy="7" r="4"/><path d="M22 21v-2a4 4 0 0 0-3-3.87"/><path d="M16 3.13a4 4 0 0 1 0 7.75"/></svg>',
    shields: '<svg width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><path d="M12 22s8-4 8-10V5l-8-3-8 3v7c0 6 8 10 8 10z"/><path d="m9 12 2 2 4-4"/></svg>',
    tor: '<svg width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><circle cx="12" cy="12" r="9"/><path d="M12 3a6 6 0 0 0 0 18"/><path d="M12 7a2 2 0 0 0 0 10"/><circle cx="12" cy="12" r="2"/></svg>',
    passwords: '<svg width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><circle cx="7.5" cy="15.5" r="5.5"/><path d="m21 2-9.6 9.6"/><path d="m15.5 7.5 3 3L22 7l-3-3"/></svg>',
    extensions: '<svg width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><path d="M19.439 7.85c-.049.322.059.648.289.878l1.568 1.568c.47.47.706 1.087.706 1.704s-.235 1.233-.706 1.704l-1.611 1.611a.98.98 0 0 1-.837.276c-.47-.07-.802.48-.968.925a2.501 2.501 0 1 1-3.214-3.214c.446-.166.995-.497.925-.968a.979.979 0 0 1 .276-.837l1.61-1.611a2.404 2.404 0 0 1 1.704-.706c.617 0 1.234.236 1.704.706z"/><path d="M4.5 12h4.2a2.2 2.2 0 0 1 0 4.4H7.5V20a1 1 0 0 1-1 1H4a1 1 0 0 1-1-1v-4.2a1 1 0 0 1 1-1h.5"/></svg>',
    downloads: '<svg width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><path d="M21 15v4a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2v-4"/><polyline points="7 10 12 15 17 10"/><line x1="12" y1="15" x2="12" y2="3"/></svg>',
    history: '<svg width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><path d="M3 12a9 9 0 1 0 9-9 9.75 9.75 0 0 0-6.74 2.74L3 8"/><path d="M3 3v5h5"/><path d="M12 7v5l4 2"/></svg>',
    bookmarks: '<svg width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><path d="m19 21-7-4-7 4V5a2 2 0 0 1 2-2h10a2 2 0 0 1 2 2v16z"/></svg>',
    about: '<svg width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><circle cx="12" cy="12" r="10"/><line x1="12" y1="16" x2="12" y2="12"/><line x1="12" y1="8" x2="12.01" y2="8"/></svg>'
  };

  const ITEMS = [
    { key: 'settings', url: 'adenix://settings', file: 'settings.html', id: 'Umum & Mulai', en: 'General & Startup', icon: 'settings' },
    { key: 'profiles', url: 'adenix://profiles', file: 'profiles.html', id: 'Profil & Sesi', en: 'Profiles & Sessions', icon: 'profiles' },
    { key: 'shields', url: 'adenix://settings#shields', file: 'settings.html#shields', id: 'Shields & Keamanan', en: 'Shields & Security', icon: 'shields', sectionId: 'shieldsSection' },
    { key: 'tor', url: 'adenix://settings#tor', file: 'settings.html#tor', id: 'Jaringan Privasi Tor', en: 'Tor Privacy Network', icon: 'tor', sectionId: 'shieldsSection' },
    { key: 'passwords', url: 'adenix://passwords', file: 'passwords.html', id: 'Sandi & Isi Otomatis', en: 'Passwords & Autofill', icon: 'passwords' },
    { key: 'extensions', url: 'adenix://extensions', file: 'extensions.html', id: 'Ekstensi', en: 'Extensions', icon: 'extensions' },
    { key: 'downloads', url: 'adenix://downloads', file: 'downloads.html', id: 'Unduhan (NexaFetch)', en: 'Downloads (NexaFetch)', icon: 'downloads' },
    { key: 'history', url: 'adenix://history', file: 'history.html', id: 'Riwayat', en: 'History', icon: 'history' },
    { key: 'bookmarks', url: 'adenix://bookmarks', file: 'bookmarks.html', id: 'Markah', en: 'Bookmarks', icon: 'bookmarks' },
    { divider: true },
    { key: 'about', url: 'adenix://settings#about', file: 'settings.html#about', id: 'Tentang Adenix', en: 'About Adenix', icon: 'about', sectionId: 'about' }
  ];

  function detectCurrentKey() {
    const file = (window.location.pathname || '').split('/').pop().toLowerCase();
    const hash = (window.location.hash || '').toLowerCase();
    if (file === 'settings.html') {
      if (hash === '#shields' || hash === '#shieldssection') return 'shields';
      if (hash === '#tor') return 'tor';
      if (hash === '#about') return 'about';
      return 'settings';
    }
    if (file === 'profiles.html') return 'profiles';
    if (file === 'passwords.html') return 'passwords';
    if (file === 'extensions.html') return 'extensions';
    if (file === 'downloads.html') return 'downloads';
    if (file === 'history.html') return 'history';
    if (file === 'bookmarks.html') return 'bookmarks';
    return 'settings';
  }

  const SUPPORTED_LANGS = ['id-ID', 'en-US', 'ms-MY', 'es-ES', 'pt-BR', 'zh-CN', 'ja-JP'];
  let currentLang = 'id-ID';
  try {
    const saved = localStorage.getItem('adenix_lang');
    if (SUPPORTED_LANGS.includes(saved)) currentLang = saved;
  } catch (_) {}

  function lookupPageKey(loc, dotPath) {
    if (!loc || !loc.pages || !dotPath) return undefined;
    const parts = String(dotPath).split('.');
    let cur = loc.pages;
    for (const p of parts) {
      if (!cur || typeof cur !== 'object' || !(p in cur)) return undefined;
      cur = cur[p];
    }
    return typeof cur === 'string' ? cur : undefined;
  }

  function applyCommonPageI18n(loc) {
    if (!loc || !loc.pages) return;
    const file = (window.location.pathname || '').split('/').pop().toLowerCase();
    const pageMap = {
      'history.html': 'history',
      'bookmarks.html': 'bookmarks',
      'downloads.html': 'downloads',
      'extensions.html': 'extensions',
      'passwords.html': 'passwords',
      'profiles.html': 'profiles'
    };
    const pk = pageMap[file];
    if (pk && loc.pages[pk] && loc.pages[pk].docTitle) {
      document.title = loc.pages[pk].docTitle;
    }
    document.querySelectorAll('[data-i18n]').forEach((el) => {
      const val = lookupPageKey(loc, el.getAttribute('data-i18n'));
      if (val !== undefined) el.textContent = val;
    });
    document.querySelectorAll('[data-i18n-html]').forEach((el) => {
      const val = lookupPageKey(loc, el.getAttribute('data-i18n-html'));
      if (val !== undefined) el.innerHTML = val;
    });
    document.querySelectorAll('[data-i18n-ph]').forEach((el) => {
      const val = lookupPageKey(loc, el.getAttribute('data-i18n-ph'));
      if (val !== undefined) el.placeholder = val;
    });
    document.querySelectorAll('[data-i18n-title]').forEach((el) => {
      const val = lookupPageKey(loc, el.getAttribute('data-i18n-title'));
      if (val !== undefined) el.title = val;
    });
  }

  function loadPageLocale(lang, onLoaded) {
    const safeLang = SUPPORTED_LANGS.includes(lang) ? lang : 'en-US';
    const cur = window.__ADENIX_PAGE_LOCALE__;
    if (cur && cur.lang === safeLang) {
      applyCommonPageI18n(cur);
      if (typeof onLoaded === 'function') onLoaded(cur);
      return;
    }
    const prev = document.getElementById('adenixLocaleScript');
    if (prev) prev.remove();
    const s = document.createElement('script');
    s.id = 'adenixLocaleScript';
    s.src = '../locales/pages/' + safeLang + '.js';
    s.onload = () => {
      const loaded = window.__ADENIX_PAGE_LOCALE__;
      applyCommonPageI18n(loaded);
      renderSidebar();
      if (typeof onLoaded === 'function') onLoaded(loaded);
      window.dispatchEvent(new CustomEvent('adenix_locale_loaded', { detail: loaded }));
    };
    document.head.appendChild(s);
  }

  function goToItem(item) {
    const curFile = (window.location.pathname || '').split('/').pop().toLowerCase();
    if (item.sectionId && curFile === 'settings.html') {
      history.replaceState(null, '', '#' + item.key);
      setActiveKey(item.key);
      if (typeof window.scrollToSettingSection === 'function') {
        window.scrollToSettingSection(item.sectionId);
      } else {
        const el = document.getElementById(item.sectionId);
        if (el) el.scrollIntoView({ behavior: 'smooth', block: 'center' });
      }
      return;
    }
    if (item.key === 'settings' && curFile === 'settings.html') {
      history.replaceState(null, '', '#top');
      setActiveKey('settings');
      window.scrollTo({ top: 0, behavior: 'smooth' });
      return;
    }
    if (window.chrome && window.chrome.webview) {
      window.chrome.webview.postMessage(JSON.stringify({ action: 'navigate', url: item.url }));
    } else {
      window.location.href = item.file;
    }
  }

  function setActiveKey(activeKey) {
    document.querySelectorAll('.adenix-sidebar .adenix-nav-item').forEach((btn) => {
      btn.classList.toggle('active', btn.dataset.shellKey === activeKey);
    });
  }

  function getSystemIsLight() {
    return window.matchMedia && window.matchMedia('(prefers-color-scheme: light)').matches;
  }

  let explicitTheme = null;

  function applyTheme(themeName) {
    const resolved = (themeName === 'light' || themeName === 'dark')
      ? themeName
      : (getSystemIsLight() ? 'light' : 'dark');
    if (document.documentElement.getAttribute('data-theme') !== resolved) {
      document.documentElement.setAttribute('data-theme', resolved);
    }
    const themeSel = document.getElementById('themeSelect');
    if (themeSel && themeSel.value !== 'system' && themeSel.value !== resolved) {
      themeSel.value = resolved;
    }
    return resolved;
  }

  function renderSidebar() {
    if (!document.body) return;
    document.body.classList.add('adenix-has-shell');

    // Remove legacy per-page <aside> so every page uses the identical shell sidebar
    document.querySelectorAll('aside').forEach((el) => {
      if (!el.classList.contains('adenix-sidebar')) el.remove();
    });

    // Move existing content nodes into a clean right-hand scrollable column
    let contentWrap = document.querySelector('.adenix-shell-content');
    if (!contentWrap) {
      contentWrap = document.createElement('div');
      contentWrap.className = 'adenix-shell-content';
      const children = Array.from(document.body.childNodes);
      for (const node of children) {
        if (node.nodeType === 1 && node.tagName === 'SCRIPT') continue;
        contentWrap.appendChild(node);
      }
      document.body.insertBefore(contentWrap, document.body.firstChild);
    }

    let sidebar = document.querySelector('aside.adenix-sidebar');
    if (!sidebar) {
      sidebar = document.createElement('aside');
      sidebar.className = 'adenix-sidebar';
      document.body.insertBefore(sidebar, contentWrap);
    }

    const activeTheme = applyTheme(explicitTheme);
    const isLight = (activeTheme === 'light');
    const logoSrc = isLight ? '../icons/adenix_logo_light.png' : '../icons/adenix_logo_dark.png';
    const isIndo = (currentLang === 'id-ID');
    const locObj = window.__ADENIX_PAGE_LOCALE__;
    const shellLabels = (locObj && locObj.lang === currentLang && locObj.shell) ? locObj.shell : null;
    const sig = activeTheme + '|' + currentLang + '|' + (shellLabels ? '1' : '0');

    if (sidebar.dataset.renderedSig !== sig) {
      const brandLabel = shellLabels ? shellLabels.title : (isIndo ? 'Pengaturan' : 'Settings');
      let html = `
        <div class="adenix-sidebar-brand">
          <img src="${logoSrc}" alt="Adenix" />
          <span class="adenix-sidebar-brand-title">${brandLabel}</span>
        </div>`;

      for (const item of ITEMS) {
        if (item.divider) {
          html += '<div class="adenix-sidebar-divider"></div>';
          continue;
        }
        const label = (shellLabels && shellLabels[item.key]) ? shellLabels[item.key] : (isIndo ? item.id : item.en);
        html += `
          <button type="button" class="adenix-nav-item" data-shell-key="${item.key}">
            ${SVGS[item.icon] || ''}
            <span>${label}</span>
          </button>`;
      }

      sidebar.innerHTML = html;
      sidebar.dataset.renderedSig = sig;
      sidebar.querySelectorAll('.adenix-nav-item').forEach((btn) => {
        btn.addEventListener('click', () => {
          const key = btn.dataset.shellKey;
          const found = ITEMS.find((it) => it.key === key);
          if (found) goToItem(found);
        });
      });
    }

    setActiveKey(detectCurrentKey());
  }

  function syncThemeAttr() {
    applyTheme(explicitTheme);
  }

  function handleHashOnSettings() {
    const file = (window.location.pathname || '').split('/').pop().toLowerCase();
    if (file !== 'settings.html') return;
    const key = detectCurrentKey();
    setActiveKey(key);
    const found = ITEMS.find((it) => it.key === key);
    if (found && found.sectionId) {
      setTimeout(() => {
        if (typeof window.scrollToSettingSection === 'function') {
          window.scrollToSettingSection(found.sectionId);
        } else {
          const el = document.getElementById(found.sectionId);
          if (el) el.scrollIntoView({ behavior: 'smooth', block: 'center' });
        }
      }, 120);
    }
  }

  window.AdenixShell = {
    setLang(lang) {
      if (!SUPPORTED_LANGS.includes(lang)) return;
      currentLang = lang;
      try { localStorage.setItem('adenix_lang', lang); } catch (_) {}
      renderSidebar();
      loadPageLocale(lang);
    },
    loadPageLocale,
    getLang() { return currentLang; },
    t(dotPath, fallback) {
      const v = lookupPageKey(window.__ADENIX_PAGE_LOCALE__, dotPath);
      return (v !== undefined) ? v : fallback;
    },
    setTheme(theme) {
      if (theme === 'light' || theme === 'dark') {
        explicitTheme = theme;
        applyTheme(theme);
        renderSidebar();
      }
    },
    refresh() {
      renderSidebar();
    },
    onAppearanceChanged(info) {
      if (!info) return;
      if (info.uiStyle) {
        document.documentElement.setAttribute('data-uistyle', info.uiStyle);
        document.querySelectorAll('#uiStyleGrid .ui-style-card').forEach((el) => {
          el.classList.toggle('active', el.getAttribute('data-style') === info.uiStyle);
        });
      }
      if (info.colorPreset) {
        document.documentElement.setAttribute('data-palette', info.colorPreset);
        document.querySelectorAll('#paletteGrid .palette-chip').forEach((el) => {
          el.classList.toggle('active', el.getAttribute('data-palette') === info.colorPreset);
        });
      }
    }
  };

  if (window.matchMedia) {
    const mq = window.matchMedia('(prefers-color-scheme: light)');
    const onMqChange = () => {
      if (explicitTheme !== null) return;
      applyTheme(mq.matches ? 'light' : 'dark');
      renderSidebar();
    };
    if (mq.addEventListener) mq.addEventListener('change', onMqChange);
    else if (mq.addListener) mq.addListener(onMqChange);
  }

  if (window.chrome && window.chrome.webview) {
    window.chrome.webview.addEventListener('message', (event) => {
      let data = event.data;
      if (typeof data === 'string') {
        try { data = JSON.parse(data); } catch (_) {}
      }
      if (!data) return;
      if ((data.type === 'languageStateResult' || data.type === 'settingsLoaded') && data.language) {
        window.AdenixShell.setLang(data.language);
      }
      if (data.type === 'settingsLoaded' && data.themeMode === 'system') {
        explicitTheme = null;
        applyTheme('system');
        renderSidebar();
      } else if ((data.type === 'languageStateResult' || data.type === 'settingsLoaded') &&
                 (data.theme === 'light' || data.theme === 'dark')) {
        window.AdenixShell.setTheme(data.theme);
      }
    });
    try {
      window.chrome.webview.postMessage(JSON.stringify({ action: 'getLanguage' }));
    } catch (_) {}
  }

  document.addEventListener('DOMContentLoaded', () => {
    syncThemeAttr();
    renderSidebar();
    handleHashOnSettings();
    loadPageLocale(currentLang);
  });

  window.addEventListener('hashchange', handleHashOnSettings);

  const themeObserver = new MutationObserver(() => {
    renderSidebar();
  });
  themeObserver.observe(document.documentElement, {
    attributes: true,
    attributeFilter: ['data-theme']
  });
})();
