'use strict';

// Versioned JSON API under /api/v1.
//
// Public catalogue reads need no account. Developer writes (upload, upload
// list, moderation) use HTTP Basic auth with the same username/password as
// the web login. Packages are submitted as JSON with base64 file data.

const cfg = require('./config');
const db = require('./db');
const auth = require('./auth');
const rl = require('./ratelimit');
const validate = require('./validate');
const publish = require('./publish');
const { submitPackage } = require('./upload');

const API_VERSION = 1;
const API_ROOT = '/api/v1';

function clientIp(req) {
  if (cfg.TRUST_PROXY) {
    const fwd = String(req.headers['x-forwarded-for'] || '').split(',')[0].trim();
    if (fwd) return fwd;
  }
  return req.socket.remoteAddress || 'unknown';
}

function sendJson(res, status, body, headers = {}) {
  const buf = Buffer.from(JSON.stringify(body));
  res.writeHead(status, {
    'Content-Type': 'application/json; charset=utf-8',
    'Content-Length': buf.length,
    'Cache-Control': 'no-store',
    'X-Content-Type-Options': 'nosniff',
    'Access-Control-Allow-Origin': '*',
    'Access-Control-Allow-Headers': 'Authorization, Content-Type',
    'Access-Control-Allow-Methods': 'GET, POST, OPTIONS',
    ...headers,
  });
  res.end(buf);
}

function apiError(res, status, code, message, headers = {}) {
  return sendJson(res, status, { ok: false, error: { code, message } }, headers);
}

function readBody(req, limit) {
  return new Promise((resolve, reject) => {
    const chunks = [];
    let total = 0;
    let over = false;
    req.on('data', (c) => {
      total += c.length;
      if (total > limit) {
        over = true;
        return;
      }
      if (!over) chunks.push(c);
    });
    req.on('end', () => {
      if (over) {
        const err = new Error('Request body too large.');
        err.status = 413;
        reject(err);
      } else {
        resolve(Buffer.concat(chunks));
      }
    });
    req.on('error', reject);
  });
}

async function readJson(req, limit, optional = false) {
  const raw = await readBody(req, limit);
  if (!raw.length) {
    if (optional) return {};
    const err = new Error('Request body is required.');
    err.status = 400;
    throw err;
  }
  const type = String(req.headers['content-type'] || '').split(';')[0].trim().toLowerCase();
  if (type !== 'application/json') {
    const err = new Error('Content-Type must be application/json.');
    err.status = 415;
    throw err;
  }
  try {
    const value = JSON.parse(raw.toString('utf8'));
    if (!value || typeof value !== 'object' || Array.isArray(value)) {
      const err = new Error('JSON body must be an object.');
      err.status = 400;
      throw err;
    }
    return value;
  } catch (err) {
    if (err.status) throw err;
    const bad = new Error('Invalid JSON body.');
    bad.status = 400;
    throw bad;
  }
}

function limitRequest(res, kind, key) {
  const lim = rl.hit(kind, key);
  if (!lim.blocked) return true;
  apiError(res, 429, 'rate_limited', 'Rate limit exceeded. Try again later.', {
    'Retry-After': String(lim.retryAfter),
  });
  return false;
}

function iso(ms) {
  return ms ? new Date(ms).toISOString() : null;
}

function decodeBasicAuth(req) {
  const header = req.headers.authorization;
  if (!header) return null;
  const m = /^Basic\s+([A-Za-z0-9+/=]+)\s*$/i.exec(String(header));
  if (!m) return null;
  const raw = Buffer.from(m[1], 'base64').toString('utf8');
  const i = raw.indexOf(':');
  if (i < 0) return null;
  return { username: raw.slice(0, i), password: raw.slice(i + 1) };
}

async function requireUser(req, res) {
  const creds = decodeBasicAuth(req);
  if (!creds) {
    apiError(res, 401, 'unauthorized', 'Authentication required (HTTP Basic).', {
      'WWW-Authenticate': 'Basic realm="PicoDeck Store API", charset="UTF-8"',
    });
    return null;
  }

  const ip = clientIp(req);
  const username = creds.username.trim();
  const userKey = username.toLowerCase();
  if (rl.blocked('login_ip', ip).blocked || rl.blocked('login_user', userKey).blocked) {
    apiError(res, 429, 'rate_limited', 'Too many authentication attempts. Try again later.');
    return null;
  }

  const row = db.userByName(username);
  const ok = row
    ? await auth.verifyPassword(creds.password, row.pass_hash)
    : (await auth.burnPasswordTime(creds.password), false);

  if (!ok) {
    rl.hit('login_ip', ip);
    if (userKey) rl.hit('login_user', userKey);
    apiError(res, 401, 'unauthorized', 'Wrong username or password.', {
      'WWW-Authenticate': 'Basic realm="PicoDeck Store API", charset="UTF-8"',
    });
    return null;
  }
  return { id: row.id, username: row.username, role: row.role };
}

// -- JSON representations ---------------------------------------------------

function downloadUrl(item) {
  return `/download/${item.kind}/${encodeURIComponent(item.slug)}/${encodeURIComponent(item.version)}`;
}

function assetUrl(item) {
  const dir = item.kind === 'app' ? 'apps' : 'themes';
  const ext = item.kind === 'app' ? 'pap' : 'thm';
  return `/assets/${dir}/${encodeURIComponent(item.slug)}/${encodeURIComponent(item.version)}`
    + `/${encodeURIComponent(item.slug)}.${ext}`;
}

function publicVersion(item) {
  return {
    kind: item.kind,
    slug: item.slug,
    name: item.name,
    version: item.version,
    summary: item.summary || '',
    changelog: item.changelog || '',
    size: item.size,
    sha256: item.sha256,
    downloads: item.downloads || 0,
    published_at: iso(item.created_at),
    download_url: downloadUrl(item),
    asset_url: assetUrl(item),
    chunk_size: cfg.CHUNK_SIZE,
    chunk_count: Math.ceil(item.size / cfg.CHUNK_SIZE),
  };
}

function publicDetail(item, versions) {
  return {
    ...publicVersion(item),
    versions: versions.map(publicVersion),
  };
}

function ownerItem(item) {
  return {
    id: item.id,
    kind: item.kind,
    slug: item.slug,
    name: item.name,
    version: item.version,
    summary: item.summary || '',
    changelog: item.changelog || '',
    status: item.status,
    reason: item.reason || '',
    size: item.size,
    sha256: item.sha256,
    downloads: item.downloads || 0,
    submitted_at: iso(item.created_at),
    ...(item.uploader ? { uploader: item.uploader } : {}),
  };
}

// -- Query helpers ----------------------------------------------------------

function parseListParams(url, res) {
  const q = String(url.searchParams.get('q') || '').trim();
  if (q.length > 100) {
    apiError(res, 400, 'bad_query', 'q must be 100 characters or fewer.');
    return null;
  }

  const sort = String(url.searchParams.get('sort') || 'name').trim().toLowerCase();
  if (!['name', 'newest', 'downloads'].includes(sort)) {
    apiError(res, 400, 'bad_query', 'sort must be name, newest or downloads.');
    return null;
  }

  const intParam = (name, def, min, max) => {
    const raw = url.searchParams.get(name);
    if (raw == null || raw === '') return def;
    if (!/^\d+$/.test(raw)) return null;
    const n = Number(raw);
    if (n < min || n > max) return null;
    return n;
  };
  const limit = intParam('limit', 50, 1, 100);
  const offset = intParam('offset', 0, 0, 1000000);
  if (limit == null || offset == null) {
    apiError(res, 400, 'bad_query', 'limit must be 1..100 and offset a non-negative integer.');
    return null;
  }
  return { q, sort, limit, offset };
}

function matchesQuery(item, q) {
  if (!q) return true;
  const needle = q.toLowerCase();
  return [item.slug, item.name, item.summary, item.changelog]
    .some((v) => String(v || '').toLowerCase().includes(needle));
}

function sortItems(items, sort) {
  const byName = (a, b) => String(a.name).toLowerCase().localeCompare(String(b.name).toLowerCase());
  if (sort === 'newest') {
    return items.sort((a, b) => (b.created_at - a.created_at) || byName(a, b));
  }
  if (sort === 'downloads') {
    return items.sort((a, b) => ((b.downloads || 0) - (a.downloads || 0)) || byName(a, b));
  }
  return items.sort(byName);
}

function listResponse(url, res, kind, items) {
  const params = parseListParams(url, res);
  if (!params) return;

  const filtered = items.filter((it) => matchesQuery(it, params.q));
  sortItems(filtered, params.sort);
  const total = filtered.length;
  const page = filtered.slice(params.offset, params.offset + params.limit);

  return sendJson(res, 200, {
    api_version: API_VERSION,
    kind: kind === 'app' ? 'app' : 'theme',
    query: params.q,
    sort: params.sort,
    total,
    limit: params.limit,
    offset: params.offset,
    items: page.map(publicVersion),
  });
}

function apiIndex() {
  return {
    name: 'PicoDeck Store API',
    api_version: API_VERSION,
    base_url: API_ROOT,
    authentication: {
      public_reads: 'None',
      writes_and_account: 'HTTP Basic (store username and password)',
    },
    endpoints: {
      stats: 'GET /api/v1/stats',
      apps: 'GET /api/v1/apps?q=&sort=name|newest|downloads&limit=&offset=',
      app: 'GET /api/v1/apps/:slug',
      themes: 'GET /api/v1/themes?q=&sort=name|newest|downloads&limit=&offset=',
      theme: 'GET /api/v1/themes/:slug',
      search: 'GET /api/v1/search?q=&kind=app|theme&sort=&limit=&offset=',
      me: 'GET /api/v1/me (Basic auth)',
      upload_app: 'POST /api/v1/apps (Basic auth, JSON)',
      upload_theme: 'POST /api/v1/themes (Basic auth, JSON)',
      pending: 'GET /api/v1/admin/pending (reviewer/admin)',
      approve: 'POST /api/v1/admin/items/:id/approve (reviewer/admin)',
      reject: 'POST /api/v1/admin/items/:id/reject (reviewer/admin)',
    },
  };
}

// -- handlers ---------------------------------------------------------------

function handleCatalogue(req, res, url, kind) {
  const items = db.approvedLatest(kind);
  return listResponse(url, res, kind, items);
}

function handleItem(req, res, kind, slug) {
  if (!/^[a-z0-9_-]{1,24}$/.test(slug)) {
    return apiError(res, 404, 'not_found', 'Item not found.');
  }
  const item = db.itemBySlug(kind, slug);
  if (!item) return apiError(res, 404, 'not_found', 'Item not found.');
  const versions = db.versionsOf(kind, slug);
  return sendJson(res, 200, {
    api_version: API_VERSION,
    item: publicDetail(item, versions),
  });
}

function handleSearch(req, res, url) {
  const params = parseListParams(url, res);
  if (!params) return;
  const q = params.q;
  if (!q) return apiError(res, 400, 'bad_query', 'q is required.');

  const kindParam = String(url.searchParams.get('kind') || '').trim().toLowerCase();
  if (kindParam && kindParam !== 'app' && kindParam !== 'theme') {
    return apiError(res, 400, 'bad_query', 'kind must be app or theme.');
  }

  let items = [];
  if (!kindParam || kindParam === 'app') items = items.concat(db.approvedLatest('app'));
  if (!kindParam || kindParam === 'theme') items = items.concat(db.approvedLatest('theme'));
  const filtered = items.filter((it) => matchesQuery(it, q));
  sortItems(filtered, params.sort);
  const total = filtered.length;
  const page = filtered.slice(params.offset, params.offset + params.limit);

  return sendJson(res, 200, {
    api_version: API_VERSION,
    query: q,
    kind: kindParam || 'all',
    sort: params.sort,
    total,
    limit: params.limit,
    offset: params.offset,
    items: page.map(publicVersion),
  });
}

async function handleUpload(req, res, user, kind) {
  if (!limitRequest(res, 'api_write', `u:${user.id}`)) return;
  const userLimit = rl.hit('upload_user', String(user.id));
  const ipLimit = rl.hit('upload_ip', clientIp(req));
  if (userLimit.blocked || ipLimit.blocked) {
    return apiError(res, 429, 'rate_limited', 'Upload limit reached. Try again later.');
  }

  let body;
  try {
    body = await readJson(req, Math.ceil(cfg.MAX_UPLOAD * 4 / 3) + cfg.MAX_FORM);
  } catch (err) {
    return apiError(res, err.status || 400, err.status === 413 ? 'too_large' : 'bad_request', err.message);
  }

  if (typeof body.data !== 'string' || !body.data.trim()) {
    return apiError(res, 400, 'bad_request', 'data (base64 package contents) is required.');
  }
  const b64 = body.data.replace(/\s+/g, '');
  if (!b64 || !/^[A-Za-z0-9+/]+={0,2}$/.test(b64) || b64.length % 4 !== 0) {
    return apiError(res, 400, 'bad_request', 'data must be standard base64.');
  }
  if (Math.floor(b64.length * 3 / 4) - (b64.endsWith('==') ? 2 : b64.endsWith('=') ? 1 : 0) > cfg.MAX_UPLOAD) {
    return apiError(res, 413, 'too_large', 'File is larger than 2 MB.');
  }

  const file = Buffer.from(b64, 'base64');
  const result = submitPackage(user, {
    kind,
    slug: body.slug,
    version: body.version,
    name: body.name,
    summary: body.summary,
    changelog: body.changelog,
    sha256: body.sha256,
    file,
  });
  if (!result.ok) {
    return apiError(res, result.status || 400, 'upload_failed', result.error);
  }
  return sendJson(res, 201, {
    ok: true,
    status: 'pending',
    item: ownerItem(result.item),
  });
}

function handleMe(req, res, user) {
  const items = db.itemsByUser(user.id);
  return sendJson(res, 200, {
    ok: true,
    user: { id: user.id, username: user.username, role: user.role },
    uploads: items.map(ownerItem),
  });
}

function handlePending(req, res, user) {
  if (user.role !== 'admin' && user.role !== 'reviewer') {
    return apiError(res, 403, 'forbidden', 'Moderator access only.');
  }
  const items = db.pendingItems();
  return sendJson(res, 200, {
    ok: true,
    items: items.map(ownerItem),
  });
}

async function handleModeration(req, res, user, id, action) {
  if (user.role !== 'admin' && user.role !== 'reviewer') {
    return apiError(res, 403, 'forbidden', 'Moderator access only.');
  }
  if (!limitRequest(res, 'api_write', `u:${user.id}`)) return;

  const item = db.itemById(id);
  if (!item) return apiError(res, 404, 'not_found', 'Item not found.');
  if (item.status !== 'pending') {
    return apiError(res, 409, 'already_reviewed', 'That item was already reviewed.');
  }

  if (action === 'approve') {
    try {
      await readBody(req, cfg.MAX_FORM);
    } catch (_) {
      return apiError(res, 413, 'too_large', 'Request body too large.');
    }
    db.setStatus(item.id, 'approved', user.id, '');
    const report = publish.publishAll();
    db.audit(user.id, 'approve', `${item.kind}/${item.slug}@${item.version}`,
      report.errors.join('; '));
    return sendJson(res, 200, {
      ok: true,
      item: publicVersion(db.itemById(item.id)),
      warnings: report.errors,
    });
  }

  let body;
  try {
    body = await readJson(req, cfg.MAX_FORM, true);
  } catch (err) {
    return apiError(res, err.status || 400, err.status === 413 ? 'too_large' : 'bad_request', err.message);
  }
  const reason = validate.cleanText(body.reason, 200) || 'Does not meet the store rules.';
  db.setStatus(item.id, 'rejected', user.id, reason);
  db.audit(user.id, 'reject', `${item.kind}/${item.slug}@${item.version}`, reason);
  return sendJson(res, 200, {
    ok: true,
    item: ownerItem(db.itemById(item.id)),
  });
}

async function handle(req, res, ctx) {
  const { url, method } = ctx;
  let pathname = ctx.pathname;
  if (pathname.length > 1) pathname = pathname.replace(/\/+$/, '');

  if (method === 'OPTIONS') {
    res.writeHead(204, {
      'Access-Control-Allow-Origin': '*',
      'Access-Control-Allow-Headers': 'Authorization, Content-Type',
      'Access-Control-Allow-Methods': 'GET, POST, OPTIONS',
      'Access-Control-Max-Age': '600',
    });
    res.end();
    return;
  }

  if (pathname !== '/api' && pathname !== API_ROOT && !pathname.startsWith(API_ROOT + '/')) {
    return apiError(res, 404, 'not_found', 'API endpoint not found.');
  }

  if (method !== 'GET' && method !== 'POST') {
    return apiError(res, 405, 'method_not_allowed', 'Method not allowed.', { Allow: 'GET, POST, OPTIONS' });
  }

  if (method === 'GET') {
    const readLimit = rl.hit('api_read', clientIp(req));
    if (readLimit.blocked) {
      return apiError(res, 429, 'rate_limited', 'Rate limit exceeded. Try again later.', {
        'Retry-After': String(readLimit.retryAfter),
      });
    }
  }

  if (pathname === '/api' || pathname === API_ROOT) {
    if (method !== 'GET') return apiError(res, 405, 'method_not_allowed', 'Method not allowed.');
    return sendJson(res, 200, apiIndex());
  }

  if (pathname === `${API_ROOT}/stats` && method === 'GET') {
    const s = db.stats();
    return sendJson(res, 200, {
      api_version: API_VERSION,
      apps: s.apps,
      themes: s.themes,
      developers: s.users,
    });
  }

  if (pathname === `${API_ROOT}/apps` && method === 'GET') {
    return handleCatalogue(req, res, url, 'app');
  }
  if (pathname === `${API_ROOT}/themes` && method === 'GET') {
    return handleCatalogue(req, res, url, 'theme');
  }

  let m = new RegExp(`^${API_ROOT}/(apps|themes)/([a-z0-9_-]{1,24})$`).exec(pathname);
  if (m && method === 'GET') {
    return handleItem(req, res, m[1] === 'apps' ? 'app' : 'theme', m[2]);
  }

  if (pathname === `${API_ROOT}/search` && method === 'GET') {
    return handleSearch(req, res, url);
  }

  if (pathname === `${API_ROOT}/me` && method === 'GET') {
    const user = await requireUser(req, res);
    if (!user) return;
    return handleMe(req, res, user);
  }

  if ((pathname === `${API_ROOT}/apps` || pathname === `${API_ROOT}/themes`) && method === 'POST') {
    const user = await requireUser(req, res);
    if (!user) return;
    return handleUpload(req, res, user, pathname.endsWith('/apps') ? 'app' : 'theme');
  }

  if (pathname === `${API_ROOT}/admin/pending` && method === 'GET') {
    const user = await requireUser(req, res);
    if (!user) return;
    return handlePending(req, res, user);
  }

  m = new RegExp(`^${API_ROOT}/admin/items/(\\d+)/(approve|reject)$`).exec(pathname);
  if (m && method === 'POST') {
    const user = await requireUser(req, res);
    if (!user) return;
    return handleModeration(req, res, user, Number(m[1]), m[2]);
  }

  return apiError(res, 404, 'not_found', 'API endpoint not found.');
}

module.exports = { handle, API_ROOT, API_VERSION };
