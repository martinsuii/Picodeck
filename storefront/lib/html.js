'use strict';

// Server-rendered pages. No client framework: every page is a plain document
// so it stays readable with JS disabled and cheap to serve.

const cfg = require('./config');

function esc(value) {
  return String(value == null ? '' : value)
    .replace(/&/g, '&amp;')
    .replace(/</g, '&lt;')
    .replace(/>/g, '&gt;')
    .replace(/"/g, '&quot;')
    .replace(/'/g, '&#39;');
}

function bytes(n) {
  if (n == null) return '—';
  if (n < 1024) return `${n} B`;
  if (n < 1024 * 1024) return `${(n / 1024).toFixed(n < 10240 ? 1 : 0)} KB`;
  return `${(n / 1024 / 1024).toFixed(1)} MB`;
}

function when(ms) {
  if (!ms) return '—';
  return new Date(ms).toISOString().slice(0, 10);
}

function nav(user) {
  const items = [
    ['/', 'Store'],
    ['/apps', 'Apps'],
    ['/themes', 'Themes'],
  ];
  if (user) items.push(['/upload', 'Upload'], ['/me', 'My uploads']);
  if (user && (user.role === 'admin' || user.role === 'reviewer')) items.push(['/admin', 'Moderation']);
  if (user && user.role === 'admin') items.push(['/admin/users', 'Users']);

  return items.map(([href, label]) => `<a href="${href}">${esc(label)}</a>`).join('');
}

function account(user) {
  if (!user) {
    return `<a class="head-link" href="/login">Log in</a>
      <a class="btn btn-small" href="/register">Register</a>`;
  }
  return `<a class="head-link" href="/me">${esc(user.username)}</a>
    <form method="post" action="/logout" class="inline">
      <input type="hidden" name="_csrf" value="${esc(user.csrf)}">
      <button class="link-btn" type="submit">Log out</button>
    </form>`;
}

function layout(opts) {
  const { title, description, user, body } = opts;
  const canonical = cfg.BASE_URL + (opts.path || '/');
  return `<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<meta name="color-scheme" content="light dark">
<meta name="description" content="${esc(description || 'PicoDeck app and theme store.')}">
<meta property="og:title" content="${esc(title)} · PicoDeck">
<meta property="og:description" content="${esc(description || '')}">
<meta property="og:type" content="website">
<link rel="canonical" href="${esc(canonical)}">
<script src="/theme-init.js"></script>
<link rel="icon" href="/favicon.svg" type="image/svg+xml">
<link rel="stylesheet" href="/style.css">
<title>${esc(title)} · PicoDeck</title>
</head>
<body>
<header class="site-head">
  <div class="wrap head-inner">
    <a class="brand" href="/">
      <span class="brand-mark">P</span>
      <span class="brand-text">
        <span class="brand-name">PicoDeck</span>
        <span class="brand-sub">Store</span>
      </span>
    </a>
    <nav class="mainnav">${nav(user)}</nav>
    <div class="head-actions">
      <button class="theme-btn" id="themeBtn" type="button" aria-label="Toggle dark mode">Dark</button>
      ${account(user)}
    </div>
  </div>
</header>
<main class="wrap content">
${body}
</main>
<footer class="site-foot">
  <div class="wrap foot-inner">
    <div>PicoDeck <span class="mono">v1.0.1</span> — apps and themes for the PicoPad Arcade.</div>
    <div class="foot-links">
      <a href="/api/v1">API</a>
      <a href="https://msuii.dev/Picodeck/">Docs</a>
      <a href="https://github.com/martinsuii/Picodeck">GitHub</a>
      <a href="https://github.com/MakerClassCZ/picopad-arcade-launcher">Base launcher</a>
    </div>
  </div>
</footer>
<script src="/app.js"></script>
</body>
</html>`;
}

function list(rows) {
  if (!rows.length) return '<p class="empty">Nothing here yet.</p>';
  return `<ul class="cards">${rows.join('')}</ul>`;
}

function card(item, href) {
  const badge = item.kind === 'app' ? 'App' : 'Theme';
  return `<li class="card">
    <div class="card-top">
      <span class="tag">${badge}</span>
      <span class="meta">v${esc(item.version)}</span>
    </div>
    <h3><a href="${href}">${esc(item.name)}</a></h3>
    <p>${esc(item.summary || 'No description.')}</p>
    <div class="card-foot">
      <span class="meta">${bytes(item.size)}</span>
      <span class="meta">${item.downloads || 0} downloads</span>
    </div>
  </li>`;
}

function flash(req) {
  const q = new URL(req.url, 'http://x').searchParams;
  const ok = q.get('ok');
  const err = q.get('err');
  if (!ok && !err) return '';
  if (err) return `<p class="flash err">${esc(err)}</p>`;
  return `<p class="flash ok">${esc(ok)}</p>`;
}

module.exports = { esc, bytes, when, layout, list, card, flash, nav };
