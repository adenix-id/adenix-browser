(function () {
  if (window.AdenixI18n) return;

  const SUPPORTED_LANGS = ['id-ID', 'en-US', 'ms-MY', 'es-ES', 'pt-BR', 'zh-CN', 'ja-JP'];
  let currentLang = 'en-US';
  try {
    const sp = new URLSearchParams(location.search || '');
    const qLang = sp.get('lang');
    const saved = qLang || localStorage.getItem('adenix_lang');
    if (saved && SUPPORTED_LANGS.includes(saved)) currentLang = saved;
  } catch (_) {}

  function normalizeLang(lang) {
    if (!lang) return 'en-US';
    return SUPPORTED_LANGS.includes(lang) ? lang : 'en-US';
  }

  function resolvePath(root, dotPath) {
    if (!root || !dotPath) return undefined;
    return String(dotPath).split('.').reduce(
      (acc, k) => (acc && acc[k] !== undefined ? acc[k] : undefined),
      root
    );
  }

  function t(dotPath, fallback) {
    const loc = window.__ADENIX_PAGE_LOCALE__;
    if (!loc) return fallback;
    let val = resolvePath(loc.pages, dotPath);
    if (val === undefined) val = resolvePath(loc, dotPath);
    return val !== undefined ? val : fallback;
  }

  function applyDomI18n() {
    const loc = window.__ADENIX_PAGE_LOCALE__;
    if (!loc) return;
    document.querySelectorAll('[data-i18n]').forEach((el) => {
      const val = t(el.dataset.i18n, undefined);
      if (val !== undefined) el.textContent = val;
    });
    document.querySelectorAll('[data-i18n-html]').forEach((el) => {
      const val = t(el.dataset.i18nHtml, undefined);
      if (val !== undefined) el.innerHTML = val;
    });
    document.querySelectorAll('[data-i18n-ph]').forEach((el) => {
      const val = t(el.dataset.i18nPh, undefined);
      if (val !== undefined) el.setAttribute('placeholder', val);
    });
    document.querySelectorAll('[data-i18n-title]').forEach((el) => {
      const val = t(el.dataset.i18nTitle, undefined);
      if (val !== undefined) el.setAttribute('title', val);
    });
    const docKey = document.body && document.body.dataset ? document.body.dataset.docI18n : '';
    if (docKey) {
      const titleVal = t(docKey, undefined);
      if (titleVal !== undefined) document.title = titleVal;
    }
  }

  function load(lang, onLoaded) {
    const norm = normalizeLang(lang);
    currentLang = norm;
    try { localStorage.setItem('adenix_lang', norm); } catch (_) {}
    document.documentElement.setAttribute('lang', norm);

    if (window.__ADENIX_PAGE_LOCALE__ && window.__ADENIX_PAGE_LOCALE__.lang === norm) {
      applyDomI18n();
      if (typeof onLoaded === 'function') onLoaded(window.__ADENIX_PAGE_LOCALE__);
      window.dispatchEvent(new CustomEvent('adenix_locale_loaded', { detail: window.__ADENIX_PAGE_LOCALE__ }));
      return;
    }

    const old = document.getElementById('adenixPageLocaleScript');
    if (old && old.dataset.lang === norm) {
      if (typeof onLoaded === 'function') old.addEventListener('load', () => onLoaded(window.__ADENIX_PAGE_LOCALE__), { once: true });
      return;
    }
    if (old) old.remove();

    const s = document.createElement('script');
    s.id = 'adenixPageLocaleScript';
    s.dataset.lang = norm;
    s.src = `../locales/pages/${norm}.js`;
    s.onload = () => {
      applyDomI18n();
      if (typeof onLoaded === 'function') onLoaded(window.__ADENIX_PAGE_LOCALE__);
      window.dispatchEvent(new CustomEvent('adenix_locale_loaded', { detail: window.__ADENIX_PAGE_LOCALE__ }));
    };
    document.head.appendChild(s);
  }

  window.AdenixI18n = {
    SUPPORTED_LANGS,
    t,
    load,
    applyDomI18n,
    getLang: () => currentLang,
    syncFromPayload: (data, onLoaded) => {
      if (!data) return;
      const l = data.lang || (data.isIndo === false ? 'en-US' : null);
      if (l) load(l, onLoaded);
    }
  };

  if (window.chrome && window.chrome.webview) {
    window.chrome.webview.addEventListener('message', (event) => {
      let data = event.data;
      if (typeof data === 'string') { try { data = JSON.parse(data); } catch (_) {} }
      if (!data) return;
      if (data.type === 'languageStateResult' || data.type === 'settingsLoaded') {
        const nextLang = data.lang || (data.language) || (data.isIndo === false ? 'en-US' : 'id-ID');
        load(nextLang);
      } else if (data.lang) {
        load(data.lang);
      }
    });
    const req = () => window.chrome.webview.postMessage(JSON.stringify({ action: 'getLanguage' }));
    if (document.readyState === 'loading') window.addEventListener('DOMContentLoaded', req);
    else req();
  }

  const init = () => load(currentLang);
  if (document.readyState === 'loading') window.addEventListener('DOMContentLoaded', init);
  else init();
})();
