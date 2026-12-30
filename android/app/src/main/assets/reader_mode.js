(function () {
  const OVERLAY_ID = 'adenix-reader-overlay';
  const existing = document.getElementById(OVERLAY_ID);
  if (existing) {
    existing.remove();
    document.documentElement.style.overflow = '';
    return 'closed';
  }

  function pickArticleRoot() {
    const selectors = ['article', 'main', '[role="main"]', '.post-content', '.entry-content', '.article-content', '#content'];
    for (const sel of selectors) {
      const el = document.querySelector(sel);
      if (el && (el.innerText || '').trim().length > 250) return el;
    }
    let best = document.body;
    let bestScore = 0;
    document.querySelectorAll('div, section').forEach(node => {
      if (node.closest('nav, header, footer, aside')) return;
      let score = 0;
      node.querySelectorAll(':scope > p, :scope > h2, :scope > h3').forEach(p => {
        score += (p.innerText || '').trim().length;
      });
      if (score > bestScore) {
        bestScore = score;
        best = node;
      }
    });
    return best || document.body;
  }

  const root = pickArticleRoot();
  const titleEl = document.querySelector('h1') || document.querySelector('title');
  const articleTitle = (titleEl && titleEl.innerText ? titleEl.innerText.trim() : document.title) || location.hostname;

  const clone = root.cloneNode(true);
  clone.querySelectorAll('script, style, noscript, iframe, nav, aside, footer, form, button, svg, [aria-hidden="true"], .ads, .ad, [class*="banner"], [id*="ad-"], [class*="sidebar"]').forEach(n => n.remove());
  clone.querySelectorAll('*').forEach(el => {
    el.removeAttribute('style');
    if (el.tagName === 'IMG') {
      const src = el.getAttribute('src') || el.getAttribute('data-src') || '';
      if (!src || src.startsWith('data:image/svg')) { el.remove(); return; }
      el.setAttribute('src', src);
      el.style.maxWidth = '100%';
      el.style.height = 'auto';
      el.style.borderRadius = '10px';
      el.style.margin = '16px auto';
      el.style.display = 'block';
    }
  });

  const plainText = (clone.innerText || '').trim();
  if (plainText.length < 40) {
    return 'no_article';
  }
  const words = plainText.split(/\s+/).filter(Boolean).length;
  const readMins = Math.max(1, Math.round(words / 200));

  const overlay = document.createElement('div');
  overlay.id = OVERLAY_ID;
  overlay.style.cssText = 'position:fixed;inset:0;z-index:2147483647;overflow-y:auto;padding:24px 18px 64px;font-family:Georgia, "Segoe UI", system-ui, serif;transition:background 0.2s,color 0.2s;';

  const themes = {
    dark:  { bg: '#0f1117', card: '#161822', text: '#e5e7eb', sub: '#9ca3af', link: '#38bdf8', bar: '#1e2230', border: '#2d3348' },
    sepia: { bg: '#f4ecd8', card: '#fbf5e6', text: '#3b2f1e', sub: '#7a6850', link: '#9a4d0c', bar: '#eadec2', border: '#d9caa7' },
    light: { bg: '#f8fafc', card: '#ffffff', text: '#0f172a', sub: '#475569', link: '#0284c7', bar: '#e2e8f0', border: '#cbd5e1' }
  };

  let curTheme = (window.matchMedia && window.matchMedia('(prefers-color-scheme: light)').matches) ? 'light' : 'dark';
  let fontSize = 18;

  const toolbar = document.createElement('div');
  toolbar.style.cssText = 'position:sticky;top:0;max-width:760px;margin:0 auto 24px;padding:10px 14px;border-radius:14px;display:flex;align-items:center;justify-content:space-between;flex-wrap:wrap;gap:8px;backdrop-filter:blur(8px);z-index:2;font-family:"Segoe UI",system-ui,sans-serif;';

  const metaLeft = document.createElement('div');
  metaLeft.style.cssText = 'font-size:13px;font-weight:600;';
  metaLeft.textContent = '📖 Mode Baca • ~' + readMins + ' menit (' + words + ' kata)';

  const controls = document.createElement('div');
  controls.style.cssText = 'display:flex;align-items:center;gap:6px;';

  function mkBtn(label, onClick) {
    const b = document.createElement('button');
    b.type = 'button';
    b.textContent = label;
    b.style.cssText = 'border:none;border-radius:8px;padding:6px 10px;font-size:12px;font-weight:700;cursor:pointer;';
    b.onclick = onClick;
    return b;
  }

  const articleWrap = document.createElement('article');
  articleWrap.style.cssText = 'max-width:740px;margin:0 auto;padding:28px 30px;border-radius:16px;line-height:1.75;word-break:break-word;';

  const hTitle = document.createElement('h1');
  hTitle.textContent = articleTitle;
  hTitle.style.cssText = 'font-size:1.85em;line-height:1.28;margin:0 0 10px;font-weight:800;';

  const hostLine = document.createElement('div');
  hostLine.textContent = location.hostname + ' • ' + location.pathname;
  hostLine.style.cssText = 'font-size:13px;margin-bottom:22px;font-family:"Segoe UI",system-ui,sans-serif;word-break:break-all;';

  const bodyDiv = document.createElement('div');
  bodyDiv.innerHTML = clone.innerHTML;
  bodyDiv.querySelectorAll('h1, h2, h3').forEach(h => {
    h.style.marginTop = '1.35em';
    h.style.marginBottom = '0.5em';
    h.style.lineHeight = '1.35';
  });
  bodyDiv.querySelectorAll('p, li').forEach(p => {
    p.style.marginBottom = '0.95em';
  });

  function applyStyle() {
    const t = themes[curTheme] || themes.dark;
    overlay.style.background = t.bg;
    overlay.style.color = t.text;
    toolbar.style.background = t.bar;
    toolbar.style.border = '1px solid ' + t.border;
    articleWrap.style.background = t.card;
    articleWrap.style.border = '1px solid ' + t.border;
    articleWrap.style.fontSize = fontSize + 'px';
    hostLine.style.color = t.sub;
    bodyDiv.querySelectorAll('a').forEach(a => { a.style.color = t.link; });
    controls.querySelectorAll('button').forEach(b => {
      b.style.background = t.card;
      b.style.color = t.text;
      b.style.border = '1px solid ' + t.border;
    });
  }

  controls.appendChild(mkBtn('A-', () => { fontSize = Math.max(13, fontSize - 2); applyStyle(); }));
  controls.appendChild(mkBtn('A+', () => { fontSize = Math.min(28, fontSize + 2); applyStyle(); }));
  controls.appendChild(mkBtn('Gelap', () => { curTheme = 'dark'; applyStyle(); }));
  controls.appendChild(mkBtn('Sepia', () => { curTheme = 'sepia'; applyStyle(); }));
  controls.appendChild(mkBtn('Terang', () => { curTheme = 'light'; applyStyle(); }));
  controls.appendChild(mkBtn('✕ Tutup', () => {
    overlay.remove();
    document.documentElement.style.overflow = '';
  }));

  toolbar.appendChild(metaLeft);
  toolbar.appendChild(controls);
  articleWrap.appendChild(hTitle);
  articleWrap.appendChild(hostLine);
  articleWrap.appendChild(bodyDiv);
  overlay.appendChild(toolbar);
  overlay.appendChild(articleWrap);

  document.documentElement.style.overflow = 'hidden';
  document.body.appendChild(overlay);
  applyStyle();

  window.addEventListener('keydown', function escHandler(e) {
    if (e.key === 'Escape') {
      const ov = document.getElementById(OVERLAY_ID);
      if (ov) {
        ov.remove();
        document.documentElement.style.overflow = '';
      }
      window.removeEventListener('keydown', escHandler);
    }
  });
  return 'opened';
})();
