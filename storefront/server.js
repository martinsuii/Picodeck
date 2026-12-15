'use strict';

// PicoDeck store server.
//
//   node server.js
//
// Serves the public catalogue, developer accounts, uploads and the moderation
// queue. Download traffic does not come through here: nginx serves the static
// tree produced by lib/publish.js, because the PicoPad speaks plain HTTP and
// pulls packages in 3 KB chunks.

const http = require('node:http');
const fs = require('node:fs');
const path = require('node:path');
const crypto = require('node:crypto');

const cfg = require('./lib/config');
const db = require('./lib/db');
const auth = require('./lib/auth');
const rl = require('./lib/ratelimit');
const validate = require('./lib/validate');
const devtoken = require('./lib/token');
const publish = require('./lib/publish');
const crash = require('./lib/crash');
const view = require('./lib/html');

const { esc, bytes, when } = view;

// ---------------------------------------------------------------------------
// Small HTTP helpers
// ---------------------------------------------------------------------------

function clientIp(req) {
  if (cfg.TRUST_PROXY) {
    const fwd = String(req.headers['x-forwarded-for'] || '').split(',')[0].trim();
    if (fwd) return fwd;
  }
  return req.socket.remoteAddress || 'unknown';
}

function send(res, status, body, headers = {}) {
  const buf = Buffer.isBuffer(body) ? body : Buffer.from(String(body));
  res.writeHead(status, {
    'Content-Length': buf.length,
    'X-Content-Type-Options': 'nosniff',
    'Referrer-Policy': 'same-origin',
    ...headers,
  });
  res.end(buf);
}

function html(res, status, text, headers = {}) {
  send(res, status, text, {
    'Content-Type': 'text/html; charset=utf-8',
    ...headers,
  });
}

function redirect(res, location, extraHeaders = {}) {
  res.writeHead(303, { Location: location, ...extraHeaders });
  res.end();
}

function notFound(res) {
  html(res, 404, view.layout({
    title: 'Not found',
    description: 'That page does not exist.',
    user: null,
    body: '<h1>Not found</h1><p>That page does not exist. <a href="/">Back to the store</a>.</p>',
  }));
}

function readBody(req, limit) {
  return new Promise((resolve, reject) => {
    const chunks = [];
    let total = 0;
    req.on('data', (c) => {
      total += c.length;
      if (total > limit) {
        reject(new Error('Request body too large.'));
        req.destroy();
        return;
      }
      chunks.push(c);
    });
    req.on('end', () => resolve(Buffer.concat(chunks)));
    req.on('error', reject);
  });
}

function parseUrlEncoded(buf) {
  const out = {};
  for (const [k, v] of new URLSearchParams(buf.toString('utf8'))) out[k] = v;
  return out;
}

// Buffers the whole multipart body (uploads are capped at 2 MB) and splits it
// on the boundary. latin1 is a lossless byte<->string mapping, so binary file
// contents survive the round trip.
function parseMultipart(buf, contentType) {
  const m = /boundary=(?:"([^"]+)"|([^;]+))/i.exec(contentType || '');
  const boundary = m && (m[1] || m[2]);
  if (!boundary) throw new Error('Missing multipart boundary.');

  const raw = buf.toString('latin1');
  const parts = raw.split('--' + boundary);
  const fields = {};
  let file = null;

  for (let part of parts) {
    if (!part || part === '--\r\n' || part === '--') continue;
    if (part.startsWith('\r\n')) part = part.slice(2);
    const sep = part.indexOf('\r\n\r\n');
    if (sep < 0) continue;
    const head = part.slice(0, sep);
    let body = part.slice(sep + 4);
    if (body.endsWith('\r\n')) body = body.slice(0, -2);

    const nameMatch = /name="([^"]*)"/i.exec(head);
    if (!nameMatch) continue;
    const filenameMatch = /filename="([^"]*)"/i.exec(head);

    if (filenameMatch) {
      if (filenameMatch[1]) {
        file = {
          field: nameMatch[1],
          filename: filenameMatch[1],
          data: Buffer.from(body, 'latin1'),
        };
      }
    } else {
      fields[nameMatch[1]] = Buffer.from(body, 'latin1').toString('utf8');
    }
  }

  return { fields, file };
}

// -- auth helpers ----------------------------------------------------------

function currentUser(req) {
  const s = auth.currentSession(req);
  if (!s) return null;
  return { id: s.user_id, username: s.username, role: s.role, csrf: s.csrf };
}

function sessionCookie(req, value, maxAge) {
  let cookie = auth.cookieHeader(auth.COOKIE, value, maxAge);
  const proto = String(req.headers['x-forwarded-proto'] || '').split(',')[0].trim();
  if (proto === 'https' || cfg.BASE_URL.startsWith('https:')) cookie += '; Secure';
  return cookie;
}

function sameOrigin(req) {
  const origin = req.headers.origin;
  if (!origin) return true;
  try {
    return new URL(origin).host === String(req.headers.host || '');
  } catch {
    return false;
  }
}

function checkCsrf(req, user, fields) {
  if (!user) return sameOrigin(req);
  if (!sameOrigin(req)) return false;
  return auth.sameText(fields._csrf || '', user.csrf);
}

function page(req, user, opts) {
  return view.layout({ ...opts, user, path: new URL(req.url, 'http://x').pathname });
}

// ---------------------------------------------------------------------------
// Pages
// ---------------------------------------------------------------------------

function homePage(req, user) {
  const apps = db.approvedLatest('app').slice(0, 6);
  const themes = db.approvedLatest('theme').slice(0, 6);
  const stats = db.stats();

  const body = `
  <section class="hero">
    <div class="kicker">PicoDeck store</div>
    <h1>Apps and themes<br>for the PicoPad.</h1>
    <p class="lead">Everything here is reviewed before it is published. Install from the
      PicoPad over WiFi, or download the package and copy it to the SD card by hand.</p>
    <div class="actions">
      <a class="btn" href="/apps">Browse apps</a>
      <a class="btn btn-ghost" href="/themes">Browse themes</a>
    </div>
    <div class="stats">
      <span><strong>${stats.apps}</strong> apps</span>
      <span><strong>${stats.themes}</strong> themes</span>
      <span><strong>${stats.users}</strong> developers</span>
    </div>
  </section>

  <section class="section">
    <div class="section-head"><h2>Latest apps</h2><a href="/apps">All apps</a></div>
    ${view.list(apps.map((a) => view.card(a, `/apps/${a.slug}`)))}
  </section>

  <section class="section">
    <div class="section-head"><h2>Latest themes</h2><a href="/themes">All themes</a></div>
    ${view.list(themes.map((t) => view.card(t, `/themes/${t.slug}`)))}
  </section>

  <section class="section prose">
    <h2>Installing</h2>
    <h3>From the PicoPad</h3>
    <p>Connect WiFi in <code>SETTINGS &gt; WIFI</code>, then use
       <code>APPS &gt; App Store &gt; From internet</code> for apps and
       <code>SETTINGS &gt; Themes &gt; Install from internet</code> for themes.</p>
    <h3>From an SD card</h3>
    <p>Download the package below, copy <code>.PAP</code> files to <code>/Apps</code>
       and <code>.Thm</code> files to <code>/Themes</code>, then install or select
       them on the device.</p>
  </section>`;

  return page(req, user, {
    title: 'Apps and themes for the PicoPad',
    description: 'Browse and download reviewed PicoDeck apps and themes for the PicoPad Arcade.',
    body,
  });
}

function cataloguePage(req, user, kind) {
  const items = db.approvedLatest(kind);
  const isApp = kind === 'app';
  const title = isApp ? 'Apps' : 'Themes';

  const body = `
  <h1>${title}</h1>
  <p class="subtitle">${isApp
    ? 'Programs for the PicoDeck launcher. Each package contains a compiled app image.'
    : 'Theme files that restyle the boot screen, screensaver and menus.'}</p>
  ${view.flash(req)}
  ${view.list(items.map((i) => view.card(i, `/${isApp ? 'apps' : 'themes'}/${i.slug}`)))}
  <p class="note">Want yours here? <a href="/register">Register a developer account</a>.</p>`;

  return page(req, user, {
    title,
    description: `Reviewed PicoDeck ${title.toLowerCase()} for the PicoPad Arcade.`,
    body,
  });
}

function itemPage(req, user, kind, slug) {
  const isApp = kind === 'app';
  const base = isApp ? '/apps' : '/themes';
  const latest = db.itemBySlug(kind, slug);
  if (!latest) return null;

  const versions = db.versionsOf(kind, slug);
  const ext = isApp ? 'pap' : 'thm';
  const install = isApp
    ? `<p>Copy <code>${esc(latest.slug)}.PAP</code> to the <code>/Apps</code> folder on
        the SD card and install it from <code>APPS &gt; App Store &gt; From SD card</code>,
        or use <code>From internet</code> on the device.</p>`
    : `<p>Copy <code>${esc(latest.slug)}.Thm</code> to the <code>/Themes</code> folder on
        the SD card and pick it in <code>SETTINGS &gt; Themes</code>, or use
        <code>Install from internet</code>.</p>`;

  const rows = versions.map((v) => `<tr>
      <td>v${esc(v.version)}</td>
      <td>${bytes(v.size)}</td>
      <td>${when(v.created_at)}</td>
      <td><a href="/download/${kind}/${esc(v.slug)}/${esc(v.version)}">Download</a></td>
    </tr>`).join('');

  const body = `
  <p class="crumbs"><a href="/">Store</a> / <a href="${base}">${isApp ? 'Apps' : 'Themes'}</a></p>
  <h1>${esc(latest.name)}</h1>
  <p class="subtitle">${esc(latest.summary || 'No description provided.')}</p>
  <div class="post-meta">
    <span>${isApp ? 'App' : 'Theme'}</span><span>·</span>
    <span>v${esc(latest.version)}</span><span>·</span>
    <span>${bytes(latest.size)}</span><span>·</span>
    <span>${latest.downloads || 0} downloads</span>
  </div>

  <div class="actions">
    <a class="btn" href="/download/${kind}/${esc(latest.slug)}/${esc(latest.version)}">
      Download .${ext}
    </a>
    <a class="btn btn-ghost" href="https://msuii.dev/Picodeck/">Docs</a>
  </div>

  <div class="prose">
    <h2>Install</h2>
    ${install}
    <h2>Details</h2>
    <table>
      <tr><th>Package</th><td>${esc(latest.slug)}.${ext}</td></tr>
      <tr><th>Version</th><td>${esc(latest.version)}</td></tr>
      <tr><th>Size</th><td>${bytes(latest.size)} bytes</td></tr>
      <tr><th>SHA-256</th><td class="mono">${esc(latest.sha256)}</td></tr>
      ${latest.changelog ? `<tr><th>Notes</th><td>${esc(latest.changelog)}</td></tr>` : ''}
    </table>
    <h2>Versions</h2>
    <table>
      <thead><tr><th>Version</th><th>Size</th><th>Published</th><th></th></tr></thead>
      <tbody>${rows}</tbody>
    </table>
  </div>`;

  return page(req, user, {
    title: latest.name,
    description: latest.summary || `${latest.name} for PicoDeck.`,
    body,
  });
}

function loginPage(req, user) {
  if (user) return null;
  const body = `
  <h1>Log in</h1>
  <p class="subtitle">Developer accounts only. The store is free to browse.</p>
  ${view.flash(req)}
  <form method="post" action="/login" class="form">
    <label>Username<input name="username" autocomplete="username" required maxlength="24"></label>
    <label>Password<input name="password" type="password" autocomplete="current-password" required></label>
    <button class="btn" type="submit">Log in</button>
  </form>
  <p class="note">No account? You need a registration token from a PicoPad:
     <a href="/register">how to get one</a>.</p>`;
  return page(req, user, { title: 'Log in', body });
}

function registerPage(req, user) {
  if (user) return null;
  const body = `
  <h1>Register a developer account</h1>
  <p class="subtitle">Accounts are tied to a PicoPad. You need a one-time token
     generated on the device.</p>
  ${view.flash(req)}
  <div class="prose">
    <h2>Get your token</h2>
    <ol>
      <li>On the PicoPad open <code>FUN &gt; Calculator</code> and enter <code>789789</code>.</li>
      <li>Turn on developer mode. This creates <code>/Conf/dev.txt</code> on the SD card.</li>
      <li>Open <code>SETTINGS &gt; Credential manager</code> and generate a token.</li>
    </ol>
    <p class="note">A token can be registered once. Treat it like a password and
       do not post it anywhere.</p>
  </div>
  <form method="post" action="/register" class="form">
    <label>Token<input name="token" required maxlength="64" placeholder="PICO-DEV-XXXXXXXX-XXXXXXXX-XXXXXXXX-XXXXXXXX"></label>
    <label>Username<input name="username" required maxlength="24" pattern="[A-Za-z0-9][A-Za-z0-9_.-]{2,23}" autocomplete="username"></label>
    <label>Password<input name="password" type="password" required minlength="8" maxlength="200" autocomplete="new-password"></label>
    <label>Repeat password<input name="password2" type="password" required minlength="8" maxlength="200" autocomplete="new-password"></label>
    <button class="btn" type="submit">Create account</button>
  </form>`;
  return page(req, user, { title: 'Register', body });
}

function uploadPage(req, user) {
  if (!user) return null;
  const body = `
  <h1>Upload a package</h1>
  <p class="subtitle">Everything is held for review before it appears in the store.</p>
  ${view.flash(req)}
  <div class="prose">
    <h2>Rules</h2>
    <ul>
      <li>Apps must be built with the PicoDeck SDK and packed with <code>pack.py</code>.</li>
      <li>Only submit code you have the right to share.</li>
      <li>No packages that read credentials, block the launcher, or write outside
          their own app folder.</li>
      <li>Apps run as native code on other people's hardware. Malicious packages
          get the account removed.</li>
    </ul>
  </div>
  <form method="post" action="/upload" enctype="multipart/form-data" class="form">
    <input type="hidden" name="_csrf" value="${esc(user.csrf)}">
    <label>Type
      <select name="kind">
        <option value="app">App (.pap)</option>
        <option value="theme">Theme (.thm)</option>
      </select>
    </label>
    <label>Package file<input type="file" name="file" required accept=".pap,.thm"></label>
    <label>Short id
      <input name="slug" required maxlength="12" pattern="[a-z0-9][a-z0-9_-]{0,11}"
             placeholder="myapp">
      <span class="hint">8 characters max for apps, 11 for themes. Lowercase letters,
        digits, dash and underscore.</span>
    </label>
    <label>Version<input name="version" required maxlength="16" pattern="[0-9A-Za-z._-]{1,16}" value="1.0"></label>
    <label>Display name<input name="name" maxlength="40" placeholder="My App"></label>
    <label>Short description<textarea name="summary" maxlength="400" rows="3"></textarea></label>
    <label>Release notes<textarea name="changelog" maxlength="2000" rows="4"></textarea></label>
    <button class="btn" type="submit">Submit for review</button>
  </form>`;
  return page(req, user, { title: 'Upload', body });
}

function passwordPage(req, user) {
  if (!user) return null;
  const body = `
  <h1>Change password</h1>
  <p class="subtitle">Signed in as ${esc(user.username)}.</p>
  ${view.flash(req)}
  <form method="post" action="/password" class="form">
    <input type="hidden" name="_csrf" value="${esc(user.csrf)}">
    <label>Current password<input name="current" type="password" required autocomplete="current-password"></label>
    <label>New password<input name="password" type="password" required minlength="8" maxlength="200" autocomplete="new-password"></label>
    <label>Repeat new password<input name="password2" type="password" required minlength="8" maxlength="200" autocomplete="new-password"></label>
    <button class="btn" type="submit">Change password</button>
  </form>`;
  return page(req, user, { title: 'Change password', body });
}

async function handlePassword(req, res, user) {
  if (!user) return redirect(res, '/login');
  const fields = parseUrlEncoded(await readBody(req, cfg.MAX_FORM));
  if (!checkCsrf(req, user, fields)) {
    return redirect(res, '/password?err=' + encodeURIComponent('Session expired. Reload and try again.'));
  }

  const limit = rl.hit('login_user', `${user.username}:pw`);
  if (limit.blocked) {
    return redirect(res, '/password?err=' + encodeURIComponent('Too many attempts. Try again later.'));
  }

  const row = db.userById(user.id);
  const ok = row && await auth.verifyPassword(String(fields.current || ''), row.pass_hash);
  if (!ok) {
    return redirect(res, '/password?err=' + encodeURIComponent('Current password is wrong.'));
  }

  const next = String(fields.password || '');
  if (next.length < 8) {
    return redirect(res, '/password?err=' + encodeURIComponent('New password must be at least 8 characters.'));
  }
  if (next !== String(fields.password2 || '')) {
    return redirect(res, '/password?err=' + encodeURIComponent('New passwords do not match.'));
  }

  db.setPassword(user.id, await auth.hashPassword(next));
  auth.endSession(req);
  db.deleteSessionsForUser(user.id);   // sign out everywhere else too
  db.audit(user.id, 'password', user.username, '');
  const s = auth.startSession(user.id);
  return redirect(res, '/me?ok=' + encodeURIComponent('Password changed.'), {
    'Set-Cookie': sessionCookie(req, s.value, s.maxAge),
  });
}

function mePage(req, user) {
  if (!user) return null;
  const items = db.itemsByUser(user.id);
  const rows = items.map((i) => `<tr>
      <td>${esc(i.kind)}</td>
      <td>${esc(i.name)}</td>
      <td>v${esc(i.version)}</td>
      <td><span class="status ${esc(i.status)}">${esc(i.status)}</span></td>
      <td>${when(i.created_at)}</td>
      <td>${i.status === 'rejected' ? esc(i.reason) : ''}</td>
    </tr>`).join('');

  const body = `
  <h1>My uploads</h1>
  <p class="subtitle">Signed in as ${esc(user.username)}.</p>
  ${view.flash(req)}
  <div class="actions"><a class="btn" href="/upload">Upload a package</a></div>
  ${items.length ? `<table>
    <thead><tr><th>Type</th><th>Name</th><th>Version</th><th>Status</th><th>Submitted</th><th>Reason</th></tr></thead>
    <tbody>${rows}</tbody></table>` : '<p class="empty">No uploads yet.</p>'}`;

  return page(req, user, { title: 'My uploads', body });
}

function adminPage(req, user) {
  if (!user || (user.role !== 'admin' && user.role !== 'reviewer')) return null;
  const items = db.pendingItems();
  const rows = items.map((i) => `<tr>
      <td>${esc(i.kind)}</td>
      <td>${esc(i.name)}<div class="meta">${esc(i.slug)} · v${esc(i.version)}</div></td>
      <td>${bytes(i.size)}</td>
      <td>${esc(i.uploader || 'deleted')}</td>
      <td>${esc(i.summary || '')}</td>
      <td class="mono small">${esc(i.sha256.slice(0, 16))}…</td>
      <td>
        <a class="btn btn-small" href="/admin/${i.id}/inspect">Inspect</a>
        <form method="post" action="/admin/${i.id}/approve" class="inline">
          <input type="hidden" name="_csrf" value="${esc(user.csrf)}">
          <button class="btn btn-small" type="submit">Approve</button>
        </form>
        <form method="post" action="/admin/${i.id}/reject" class="inline">
          <input type="hidden" name="_csrf" value="${esc(user.csrf)}">
          <input name="reason" placeholder="Reason" maxlength="200" required>
          <button class="btn btn-small btn-ghost" type="submit">Reject</button>
        </form>
      </td>
    </tr>`).join('');

  const body = `
  <h1>Moderation queue</h1>
  <p class="subtitle">${items.length} waiting. Approving publishes immediately.</p>
  ${view.flash(req)}
  ${items.length ? `<div class="table-wrap"><table>
    <thead><tr><th>Type</th><th>Package</th><th>Size</th><th>Uploader</th><th>Description</th><th>SHA-256</th><th></th></tr></thead>
    <tbody>${rows}</tbody></table></div>` : '<p class="empty">Queue is empty.</p>'}
  <h2>Recently reviewed</h2>
  <div class="prose"><p>Review history is in the audit log. Rejecting keeps the file for
    your reference; it is never published.</p></div>`;

  return page(req, user, { title: 'Moderation', body });
}

function inspectPage(req, user, item) {
  if (!user || (user.role !== 'admin' && user.role !== 'reviewer')) return null;
  let preview = '';
  if (item.kind === 'app') {
    const buf = fs.readFileSync(item.file_path);
    try {
      const info = validate.parsePap(buf);
      preview = `<table>
        <tr><th>Name in package</th><td>${esc(info.name)}</td></tr>
        <tr><th>Version in package</th><td>${esc(info.version)}</td></tr>
        <tr><th>Author</th><td>${esc(info.author)}</td></tr>
        <tr><th>Files</th><td>${info.files.map((f) => `${esc(f.name)} (${bytes(f.size)})`).join('<br>')}</td></tr>
      </table>`;
    } catch (err) {
      preview = `<p class="flash err">Package does not parse: ${esc(err.message)}</p>`;
    }
  } else {
    const text = fs.readFileSync(item.file_path, 'utf8');
    try {
      const info = validate.parseTheme(Buffer.from(text));
      const rows = [
        ['Name in theme', info.name],
        ['Version in theme', info.version],
        ['Author', info.author],
        ['Description', info.description],
        ['Tags', (info.tags || []).join(', ')],
        ['Min launcher', info.min_launcher],
        ['Preview', info.preview],
      ].filter(([, v]) => v);
      preview = (rows.length ? `<table>${rows.map(([k, v]) =>
        `<tr><th>${esc(k)}</th><td>${esc(v)}</td></tr>`).join('')}</table>` : '') +
        `<pre class="mono">${esc(text.slice(0, 4000))}</pre>`;
    } catch (err) {
      preview = `<p class="flash err">Theme does not parse: ${esc(err.message)}</p>` +
        `<pre class="mono">${esc(text.slice(0, 4000))}</pre>`;
    }
  }

  const body = `
  <p class="crumbs"><a href="/admin">Moderation</a></p>
  <h1>${esc(item.name)}</h1>
  <div class="post-meta"><span>${esc(item.kind)}</span><span>·</span>
    <span>v${esc(item.version)}</span><span>·</span><span>${bytes(item.size)}</span></div>
  ${preview}
  <div class="actions">
    <form method="post" action="/admin/${item.id}/approve" class="inline">
      <input type="hidden" name="_csrf" value="${esc(user.csrf)}">
      <button class="btn" type="submit">Approve</button>
    </form>
    <form method="post" action="/admin/${item.id}/reject" class="inline">
      <input type="hidden" name="_csrf" value="${esc(user.csrf)}">
      <input name="reason" placeholder="Reason" maxlength="200" required>
      <button class="btn btn-ghost" type="submit">Reject</button>
    </form>
  </div>
  <p class="note">Downloaded file: <a href="/download/${item.kind}/${esc(item.slug)}/${esc(item.version)}">${esc(item.file_name)}</a></p>`;

  return page(req, user, { title: `Review ${item.name}`, body });
}

function usersPage(req, user) {
  if (!user || user.role !== 'admin') return null;
  const rows = db.listUsers().map((u) => `<tr>
      <td>${esc(u.username)}</td>
      <td>${esc(u.role)}</td>
      <td>${u.items}</td>
      <td>${when(u.created_at)}</td>
      <td>
        ${u.id === user.id ? '<span class="meta">you</span>' : `
        <form method="post" action="/admin/users/${u.id}/role" class="inline">
          <input type="hidden" name="_csrf" value="${esc(user.csrf)}">
          <select name="role">
            ${['developer', 'reviewer', 'admin'].map((r) =>
              `<option value="${r}" ${u.role === r ? 'selected' : ''}>${r}</option>`).join('')}
          </select>
          <button class="btn btn-small" type="submit">Set</button>
        </form>`}
      </td>
    </tr>`).join('');

  const body = `
  <h1>Users</h1>
  <p class="subtitle">Reviewers can approve and reject. Admins can also change roles.</p>
  ${view.flash(req)}
  <table>
    <thead><tr><th>Username</th><th>Role</th><th>Uploads</th><th>Joined</th><th></th></tr></thead>
    <tbody>${rows}</tbody>
  </table>
  <h2>Registration tokens</h2>
  <div class="prose"><p>${db.listTokens().length} tokens used,
    ${db.listTokens().filter((t) => t.used_by).length} linked to accounts.</p></div>`;

  return page(req, user, { title: 'Users', body });
}

// ---------------------------------------------------------------------------
// Handlers
// ---------------------------------------------------------------------------

function handleDownload(req, res, kind, slug, version) {
  if (kind !== 'app' && kind !== 'theme') return notFound(res);
  const item = db.itemBySlug(kind, slug, version);
  if (!item || item.status !== 'approved') return notFound(res);
  if (!fs.existsSync(item.file_path)) return notFound(res);

  db.bumpDownload(kind, slug, version);

  const ext = kind === 'app' ? 'pap' : 'thm';
  const name = `${slug}.${ext === 'pap' ? 'PAP' : 'Thm'}`;
  send(res, 200, fs.readFileSync(item.file_path), {
    'Content-Type': 'application/octet-stream',
    'Content-Disposition': `attachment; filename="${name}"`,
    'Cache-Control': 'public, max-age=300',
  });
}

async function handleLogin(req, res) {
  const ip = clientIp(req);
  if (!sameOrigin(req)) return html(res, 403, 'Bad origin.');

  const fields = parseUrlEncoded(await readBody(req, cfg.MAX_FORM));
  const username = String(fields.username || '').trim();
  const password = String(fields.password || '');

  const ipLimit = rl.blocked('login_ip', ip);
  const userLimit = rl.blocked('login_user', username.toLowerCase());
  if (ipLimit.blocked || userLimit.blocked) {
    return redirect(res, '/login?err=' + encodeURIComponent('Too many attempts. Try again later.'));
  }

  const row = db.userByName(username);
  const ok = row
    ? await auth.verifyPassword(password, row.pass_hash)
    : (await auth.burnPasswordTime(password), false);

  if (!ok) {
    rl.hit('login_ip', ip);
    if (username) rl.hit('login_user', username.toLowerCase());
    return redirect(res, '/login?err=' + encodeURIComponent('Wrong username or password.'));
  }

  const s = auth.startSession(row.id);
  db.audit(row.id, 'login', row.username, ip);
  return redirect(res, '/me', { 'Set-Cookie': sessionCookie(req, s.value, s.maxAge) });
}

async function handleRegister(req, res) {
  const ip = clientIp(req);
  if (!sameOrigin(req)) return html(res, 403, 'Bad origin.');

  const fields = parseUrlEncoded(await readBody(req, cfg.MAX_FORM));
  const username = String(fields.username || '').trim();
  const password = String(fields.password || '');
  const password2 = String(fields.password2 || '');
  const token = validate.normalizeToken(fields.token);

  const ipLimit = rl.hit('register_ip', ip);
  if (ipLimit.blocked) {
    return redirect(res, '/register?err=' + encodeURIComponent('Too many registrations from this address.'));
  }

  if (!validate.validUsername(username)) {
    return redirect(res, '/register?err=' + encodeURIComponent('Username: 3-24 letters, digits, dot, dash or underscore.'));
  }
  if (password.length < 8) {
    return redirect(res, '/register?err=' + encodeURIComponent('Password must be at least 8 characters.'));
  }
  if (password !== password2) {
    return redirect(res, '/register?err=' + encodeURIComponent('Passwords do not match.'));
  }

  const tokenLimit = rl.blocked('register_token', ip);
  if (tokenLimit.blocked) {
    return redirect(res, '/register?err=' + encodeURIComponent('Too many invalid tokens. Try again later.'));
  }

  // A token is only accepted if its MAC verifies against the device key.
  // There is no list of pre-issued tokens: any device can make one, and the
  // tokens table only records which ones have already been used.
  const tok = token ? devtoken.verify(token) : { ok: false, reason: 'format' };
  if (!tok.ok) {
    rl.hit('register_token', ip);
    return redirect(res, '/register?err=' + encodeURIComponent('That token is not valid or has already been used.'));
  }

  if (db.tokenByValue(tok.token)) {
    rl.hit('register_token', ip);
    return redirect(res, '/register?err=' + encodeURIComponent('That token is not valid or has already been used.'));
  }

  if (db.userByName(username)) {
    return redirect(res, '/register?err=' + encodeURIComponent('That username is taken.'));
  }

  const hash = await auth.hashPassword(password);
  const created = db.createUserWithToken(username, hash, tok.token);
  if (!created.ok) {
    if (created.reason === 'username') {
      return redirect(res, '/register?err=' + encodeURIComponent('That username is taken.'));
    }
    rl.hit('register_token', ip);
    return redirect(res, '/register?err=' + encodeURIComponent('That token is not valid or has already been used.'));
  }
  const userId = created.userId;
  db.audit(userId, 'register', username, ip);

  const s = auth.startSession(userId);
  return redirect(res, '/me?ok=' + encodeURIComponent('Account created.'), {
    'Set-Cookie': sessionCookie(req, s.value, s.maxAge),
  });
}

async function handleUpload(req, res, user) {
  if (!user) return redirect(res, '/login');

  const ip = clientIp(req);
  const userLimit = rl.hit('upload_user', String(user.id));
  const ipLimit = rl.hit('upload_ip', ip);
  if (userLimit.blocked || ipLimit.blocked) {
    return redirect(res, '/upload?err=' + encodeURIComponent('Upload limit reached. Try again later.'));
  }

  const raw = await readBody(req, cfg.MAX_UPLOAD + cfg.MAX_FORM);
  let parsed;
  try {
    parsed = parseMultipart(raw, req.headers['content-type']);
  } catch (err) {
    return redirect(res, '/upload?err=' + encodeURIComponent(err.message));
  }

  const { fields, file } = parsed;
  if (!checkCsrf(req, user, fields)) {
    return redirect(res, '/upload?err=' + encodeURIComponent('Session expired. Reload and try again.'));
  }
  if (!file || !file.data.length) {
    return redirect(res, '/upload?err=' + encodeURIComponent('Choose a file to upload.'));
  }
  if (file.data.length > cfg.MAX_UPLOAD) {
    return redirect(res, '/upload?err=' + encodeURIComponent('File is larger than 2 MB.'));
  }

  const kind = String(fields.kind || '').trim();
  if (kind !== 'app' && kind !== 'theme') {
    return redirect(res, '/upload?err=' + encodeURIComponent('Pick app or theme.'));
  }

  let meta;
  try {
    meta = kind === 'app' ? validate.parsePap(file.data) : validate.parseTheme(file.data);
  } catch (err) {
    return redirect(res, '/upload?err=' + encodeURIComponent(err.message));
  }

  const slug = String(fields.slug || '').trim().toLowerCase();
  if (!validate.validSlug(kind, slug)) {
    return redirect(res, '/upload?err=' + encodeURIComponent(
      kind === 'app'
        ? 'App id: up to 8 chars, lowercase letters, digits, dash, underscore.'
        : 'Theme id: up to 12 chars, lowercase letters, digits, dash, underscore.'));
  }

  const version = String(fields.version || meta.version || '1.0').trim();
  if (!validate.validVersion(version)) {
    return redirect(res, '/upload?err=' + encodeURIComponent('Version: up to 16 chars, letters, digits, dot, dash.'));
  }

  const name = validate.oneLine(fields.name || meta.name || slug, 40) || slug;

  if (db.itemBySlug(kind, slug, version)) {
    return redirect(res, '/upload?err=' + encodeURIComponent('That version already exists. Bump the version number.'));
  }

  const sha = crypto.createHash('sha256').update(file.data).digest('hex');
  const ext = kind === 'app' ? 'pap' : 'thm';
  const stored = path.join(cfg.UPLOAD_DIR, `${Date.now()}-${sha.slice(0, 12)}.${ext}`);
  fs.writeFileSync(stored, file.data);

  const id = db.createItem({
    kind,
    slug,
    name,
    version,
    summary: validate.cleanText(fields.summary, 400) || validate.cleanText(meta.description || '', 400),
    changelog: validate.cleanText(fields.changelog, 2000),
    file_name: `${slug}.${ext === 'pap' ? 'PAP' : 'Thm'}`,
    file_path: stored,
    sha256: sha,
    size: file.data.length,
    uploader_id: user.id,
  });

  db.audit(user.id, 'upload', `${kind}/${slug}@${version}`, `item ${id}`);
  return redirect(res, '/me?ok=' + encodeURIComponent('Submitted for review.'));
}

function handleModeration(req, res, user, id, action, fields) {
  if (!user || (user.role !== 'admin' && user.role !== 'reviewer')) {
    return redirect(res, '/login?err=' + encodeURIComponent('Moderator access only.'));
  }

  const item = db.itemById(id);
  if (!item) return notFound(res);
  if (item.status !== 'pending') {
    return redirect(res, '/admin?err=' + encodeURIComponent('That item was already reviewed.'));
  }

  if (action === 'approve') {
    db.setStatus(item.id, 'approved', user.id, '');
    const report = publish.publishAll();
    db.audit(user.id, 'approve', `${item.kind}/${item.slug}@${item.version}`,
      report.errors.join('; '));
    const err = report.errors.length ? `?err=${encodeURIComponent('Published with errors: ' + report.errors[0])}` : '?ok=Published.';
    return redirect(res, '/admin' + err);
  }

  const reason = validate.cleanText(fields.reason, 200) || 'Does not meet the store rules.';
  db.setStatus(item.id, 'rejected', user.id, reason);
  db.audit(user.id, 'reject', `${item.kind}/${item.slug}@${item.version}`, reason);
  return redirect(res, '/admin?ok=Rejected.');
}

async function handleSetRole(req, res, admin, id) {
  if (!admin || admin.role !== 'admin') return redirect(res, '/login');
  const fields = parseUrlEncoded(await readBody(req, cfg.MAX_FORM));
  if (!checkCsrf(req, admin, fields)) return redirect(res, '/admin/users?err=Session+expired.');
  if (Number(id) === admin.id) {
    return redirect(res, '/admin/users?err=' + encodeURIComponent('You cannot change your own role.'));
  }
  const role = String(fields.role || '');
  if (!['admin', 'reviewer', 'developer'].includes(role)) return notFound(res);

  const target = db.userById(Number(id));
  if (!target) return notFound(res);

  db.setRole(target.id, role);
  db.audit(admin.id, 'role', target.username, role);
  return redirect(res, '/admin/users?ok=Role+updated.');
}

// ---------------------------------------------------------------------------
// Static files (dev convenience; nginx serves these in production)
// ---------------------------------------------------------------------------

const MIME = {
  '.css': 'text/css; charset=utf-8',
  '.js': 'text/javascript; charset=utf-8',
  '.svg': 'image/svg+xml',
  '.txt': 'text/plain; charset=utf-8',
  '.json': 'application/json',
  '.ico': 'image/x-icon',
};

function serveFile(res, filePath, cache = 'public, max-age=300') {
  let stat;
  try { stat = fs.statSync(filePath); } catch { return false; }
  if (!stat.isFile()) return false;
  const ext = path.extname(filePath).toLowerCase();
  send(res, 200, fs.readFileSync(filePath), {
    'Content-Type': MIME[ext] || 'application/octet-stream',
    'Cache-Control': cache,
  });
  return true;
}

// ---------------------------------------------------------------------------
// Router
// ---------------------------------------------------------------------------

async function route(req, res) {
  const url = new URL(req.url, 'http://localhost');
  const pathname = decodeURIComponent(url.pathname);
  const method = req.method;
  const user = currentUser(req);

  // Static assets, both the public files and the generated package tree.
  const publicDir = path.join(cfg.ROOT, 'public');
  if (method === 'GET' || method === 'HEAD') {
    if (pathname === '/style.css' || pathname === '/app.js'
        || pathname === '/theme-init.js' || pathname === '/favicon.svg') {
      if (serveFile(res, path.join(publicDir, pathname), 'public, max-age=3600')) return;
    }
    if (pathname.startsWith('/assets/')) {
      const rel = pathname.slice('/assets/'.length);
      const safe = path.normalize(rel).replace(/^(\.\.[/\\])+/, '');
      const file = path.join(cfg.ASSETS_DIR, safe);
      if (file.startsWith(cfg.ASSETS_DIR) && serveFile(res, file, 'public, max-age=60')) return;
      return notFound(res);
    }
  }

  // Plaintext crash viewer for BSOD QR codes. /crash?d=<base64url> decodes
  // the compact report; any other ?param=value is echoed as plain text.
  if (method === 'GET' && pathname === '/crash') {
    let body = 'No crash data.\n';
    if (url.searchParams.has('d')) {
      const raw = url.searchParams.get('d') || '';
      const decoded = crash.decodeCrash(raw);
      body = decoded.ok ? decoded.text : raw || 'Invalid crash data.\n';
    } else {
      const first = [...url.searchParams.values()][0];
      if (first != null) body = first;
    }
    body = String(body).replace(/\r\n?/g, '\n').slice(0, 4000);
    return send(res, 200, body, {
      'Content-Type': 'text/plain; charset=utf-8',
      'Cache-Control': 'no-store',
      'Referrer-Policy': 'no-referrer',
    });
  }

  // Pages
  if (method === 'GET' && pathname === '/') {
    return html(res, 200, homePage(req, user));
  }

  if (method === 'GET' && pathname === '/apps') {
    return html(res, 200, cataloguePage(req, user, 'app'));
  }
  if (method === 'GET' && pathname === '/themes') {
    return html(res, 200, cataloguePage(req, user, 'theme'));
  }

  let m = /^\/(apps|themes)\/([a-z0-9_-]{1,24})$/.exec(pathname);
  if (method === 'GET' && m) {
    const kind = m[1] === 'apps' ? 'app' : 'theme';
    if (!db.itemBySlug(kind, m[2])) return notFound(res);
    return renderPage(res, itemPage(req, user, kind, m[2]));
  }

  m = /^\/download\/(app|theme)\/([a-z0-9_-]{1,24})\/([0-9A-Za-z._-]{1,16})$/.exec(pathname);
  if (method === 'GET' && m) {
    return handleDownload(req, res, m[1], m[2], m[3]);
  }

  if (method === 'GET' && pathname === '/login') {
    if (user) return redirect(res, '/me');
    return renderPage(res, loginPage(req, user));
  }
  if (method === 'POST' && pathname === '/login') {
    return handleLogin(req, res);
  }

  if (method === 'GET' && pathname === '/register') {
    if (user) return redirect(res, '/me');
    return renderPage(res, registerPage(req, user));
  }
  if (method === 'POST' && pathname === '/register') {
    return handleRegister(req, res);
  }

  if (method === 'POST' && pathname === '/logout') {
    const fields = parseUrlEncoded(await readBody(req, cfg.MAX_FORM));
    if (user && checkCsrf(req, user, fields)) {
      auth.endSession(req);
      db.audit(user.id, 'logout', user.username, clientIp(req));
    }
    return redirect(res, '/', { 'Set-Cookie': auth.clearCookie(auth.COOKIE) });
  }

  if (method === 'GET' && pathname === '/upload') {
    if (!user) return redirect(res, '/login?err=' + encodeURIComponent('Log in to upload.'));
    return renderPage(res, uploadPage(req, user));
  }
  if (method === 'POST' && pathname === '/upload') {
    return handleUpload(req, res, user);
  }

  if (method === 'GET' && pathname === '/me') {
    if (!user) return redirect(res, '/login');
    return renderPage(res, mePage(req, user));
  }

  if (method === 'GET' && pathname === '/password') {
    if (!user) return redirect(res, '/login');
    return renderPage(res, passwordPage(req, user));
  }
  if (method === 'POST' && pathname === '/password') {
    return handlePassword(req, res, user);
  }

  const moderator = user && (user.role === 'admin' || user.role === 'reviewer');
  const adminOnly = user && user.role === 'admin';

  if (method === 'GET' && pathname === '/admin') {
    if (!moderator) return redirect(res, '/login?err=' + encodeURIComponent('Moderator access only.'));
    return renderPage(res, adminPage(req, user));
  }

  m = /^\/admin\/(\d+)\/inspect$/.exec(pathname);
  if (method === 'GET' && m) {
    if (!moderator) return redirect(res, '/login?err=' + encodeURIComponent('Moderator access only.'));
    const item = db.itemById(Number(m[1]));
    if (!item) return notFound(res);
    return renderPage(res, inspectPage(req, user, item));
  }

  m = /^\/admin\/(\d+)\/(approve|reject)$/.exec(pathname);
  if (method === 'POST' && m) {
    const fields = parseUrlEncoded(await readBody(req, cfg.MAX_FORM));
    if (!moderator) return redirect(res, '/login?err=' + encodeURIComponent('Moderator access only.'));
    if (!checkCsrf(req, user, fields)) {
      return redirect(res, '/admin?err=' + encodeURIComponent('Session expired.'));
    }
    return handleModeration(req, res, user, Number(m[1]), m[2], fields);
  }

  if (method === 'GET' && pathname === '/admin/users') {
    if (!adminOnly) return redirect(res, '/login?err=' + encodeURIComponent('Admin access only.'));
    return renderPage(res, usersPage(req, user));
  }

  m = /^\/admin\/users\/(\d+)\/role$/.exec(pathname);
  if (method === 'POST' && m) {
    if (!adminOnly) return redirect(res, '/login?err=' + encodeURIComponent('Admin access only.'));
    return handleSetRole(req, res, user, Number(m[1]));
  }

  if (method === 'GET' && pathname === '/healthz') {
    return send(res, 200, JSON.stringify({ ok: true, ...db.stats() }), {
      'Content-Type': 'application/json',
    });
  }

  if (method === 'GET' && pathname === '/robots.txt') {
    return send(res, 200, 'User-agent: *\nAllow: /\nDisallow: /admin\nDisallow: /me\n', {
      'Content-Type': 'text/plain; charset=utf-8',
    });
  }

  if (method === 'GET' && pathname === '/sitemap.xml') {
    const urls = ['/', '/apps', '/themes',
      ...db.approvedLatest('app').map((i) => `/apps/${i.slug}`),
      ...db.approvedLatest('theme').map((i) => `/themes/${i.slug}`)];
    const xml = '<?xml version="1.0" encoding="UTF-8"?>\n'
      + '<urlset xmlns="http://www.sitemaps.org/schemas/sitemap/0.9">\n'
      + urls.map((u) => `  <url><loc>${cfg.BASE_URL}${u}</loc></url>`).join('\n')
      + '\n</urlset>\n';
    return send(res, 200, xml, { 'Content-Type': 'application/xml; charset=utf-8' });
  }

  return notFound(res);
}

function renderPage(res, text) {
  if (text == null) return notFound(res);
  return html(res, 200, text);
}

// ---------------------------------------------------------------------------
// Boot
// ---------------------------------------------------------------------------

function main() {
  db.open();
  fs.mkdirSync(cfg.ASSETS_DIR, { recursive: true });
  fs.mkdirSync(cfg.UPLOAD_DIR, { recursive: true });

  // Rebuild the public tree on boot so a manual database edit or a crash in
  // the middle of an approval heals itself.
  const report = publish.publishAll();
  if (report.errors.length) {
    console.error('publish errors:', report.errors);
  }

  setInterval(() => {
    try { db.pruneSessions(); rl.prune(); } catch (err) { console.error(err.message); }
  }, 60 * 60 * 1000).unref();

  const server = http.createServer((req, res) => {
    const started = Date.now();
    res.on('finish', () => {
      const ms = Date.now() - started;
      console.log(`${req.method} ${req.url} ${res.statusCode} ${ms}ms ${clientIp(req)}`);
    });
    route(req, res).catch((err) => {
      console.error('unhandled:', err);
      if (!res.headersSent) html(res, 500, 'Internal error.');
      else res.end();
    });
  });

  server.listen(cfg.PORT, cfg.HOST, () => {
    console.log(`PicoDeck store on http://${cfg.HOST}:${cfg.PORT}`);
    console.log(`  data:   ${cfg.DATA_DIR}`);
    console.log(`  assets: ${cfg.ASSETS_DIR}`);
  });

  for (const sig of ['SIGINT', 'SIGTERM']) {
    process.on(sig, () => {
      server.close(() => process.exit(0));
      setTimeout(() => process.exit(0), 3000).unref();
    });
  }
}

if (require.main === module) main();

module.exports = { route, main };
