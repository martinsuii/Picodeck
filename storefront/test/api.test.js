'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const crypto = require('node:crypto');
const fs = require('node:fs');
const http = require('node:http');
const os = require('node:os');
const path = require('node:path');

const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'pico-api-'));
process.env.PICO_DATA_DIR = path.join(dir, 'data');
process.env.PICO_ASSETS_DIR = path.join(dir, 'assets');

const db = require('../lib/db');
const auth = require('../lib/auth');
const { route } = require('../server');

function makePap(ini) {
  const files = [
    { name: 'APP.INI', data: Buffer.from(ini) },
    { name: 'APP.BIN', data: Buffer.alloc(256, 0x11) },
  ];
  const TOC = 40;
  const header = Buffer.alloc(12);
  header.write('PAPP', 0, 'latin1');
  header.writeUInt16LE(1, 4);
  header.writeUInt16LE(files.length, 6);
  const toc = Buffer.alloc(TOC * files.length);
  let offset = 12 + toc.length;
  files.forEach((f, i) => {
    const off = i * TOC;
    toc.write(f.name.padEnd(32, '\0'), off, 'latin1');
    toc.writeUInt32LE(offset, off + 32);
    toc.writeUInt32LE(f.data.length, off + 36);
    offset += f.data.length;
  });
  return Buffer.concat([header, toc, ...files.map((f) => f.data)]);
}

let server;
let base;
let userId;

test.before(async () => {
  db.open();
  userId = db.createUser('dev', await auth.hashPassword('password1'), 'developer');
  server = http.createServer((req, res) => {
    route(req, res).catch((err) => {
      if (!res.headersSent) res.writeHead(500);
      res.end(String(err && err.message));
    });
  });
  await new Promise((resolve) => server.listen(0, '127.0.0.1', resolve));
  base = `http://127.0.0.1:${server.address().port}`;
});

test.after(async () => {
  await new Promise((resolve) => server.close(resolve));
  fs.rmSync(dir, { recursive: true, force: true });
});

function basic(user, pass) {
  return 'Basic ' + Buffer.from(`${user}:${pass}`).toString('base64');
}

async function getJson(pathname, headers = {}) {
  const res = await fetch(base + pathname, { headers });
  const body = await res.json();
  return { res, body };
}

test('API index and empty public catalogue', async () => {
  const { res, body } = await getJson('/api/v1');
  assert.equal(res.status, 200);
  assert.equal(body.api_version, 1);
  assert.match(body.endpoints.apps, /GET \/api\/v1\/apps/);
  assert.equal(res.headers.get('access-control-allow-origin'), '*');

  const apps = await getJson('/api/v1/apps');
  assert.equal(apps.res.status, 200);
  assert.equal(apps.body.total, 0);
  assert.deepEqual(apps.body.items, []);

  const stats = await getJson('/api/v1/stats');
  assert.deepEqual(stats.body, { api_version: 1, apps: 0, themes: 0, developers: 1 });
});

test('uploads require auth and enter moderation before becoming public', async () => {
  const pap = makePap('name=Hello\nversion=1.0\nauthor=Dev\n');
  const sha = crypto.createHash('sha256').update(pap).digest('hex');
  const payload = {
    slug: 'hello',
    version: '1.0',
    name: 'Hello',
    summary: 'Says hello.',
    changelog: 'First release.',
    sha256: sha,
    data: pap.toString('base64'),
  };

  const noAuth = await fetch(base + '/api/v1/apps', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify(payload),
  });
  assert.equal(noAuth.status, 401);
  assert.equal(noAuth.headers.get('www-authenticate'), 'Basic realm="PicoDeck Store API", charset="UTF-8"');

  const upload = await fetch(base + '/api/v1/apps', {
    method: 'POST',
    headers: {
      Authorization: basic('dev', 'password1'),
      'Content-Type': 'application/json',
    },
    body: JSON.stringify(payload),
  });
  assert.equal(upload.status, 201);
  const uploaded = await upload.json();
  assert.equal(uploaded.ok, true);
  assert.equal(uploaded.status, 'pending');
  assert.equal(uploaded.item.status, 'pending');
  const itemId = uploaded.item.id;
  assert.ok(itemId > 0);

  const duplicate = await fetch(base + '/api/v1/apps', {
    method: 'POST',
    headers: {
      Authorization: basic('dev', 'password1'),
      'Content-Type': 'application/json',
    },
    body: JSON.stringify(payload),
  });
  assert.equal(duplicate.status, 409);

  const badSha = await fetch(base + '/api/v1/apps', {
    method: 'POST',
    headers: {
      Authorization: basic('dev', 'password1'),
      'Content-Type': 'application/json',
    },
    body: JSON.stringify({ ...payload, version: '1.1', sha256: '0'.repeat(64) }),
  });
  assert.equal(badSha.status, 400);

  const pub = await getJson('/api/v1/apps');
  assert.equal(pub.body.total, 0);

  const me = await getJson('/api/v1/me', { Authorization: basic('dev', 'password1') });
  assert.equal(me.res.status, 200);
  assert.equal(me.body.user.username, 'dev');
  assert.equal(me.body.uploads.length, 1);
  assert.equal(me.body.uploads[0].status, 'pending');

  db.setRole(userId, 'admin');
  const pending = await getJson('/api/v1/admin/pending', { Authorization: basic('dev', 'password1') });
  assert.equal(pending.res.status, 200);
  assert.equal(pending.body.items.length, 1);
  assert.equal(pending.body.items[0].id, itemId);

  const approve = await fetch(`${base}/api/v1/admin/items/${itemId}/approve`, {
    method: 'POST',
    headers: { Authorization: basic('dev', 'password1') },
  });
  assert.equal(approve.status, 200);
  const approved = await approve.json();
  assert.equal(approved.ok, true);
  assert.equal(approved.item.kind, 'app');
  assert.equal(approved.item.download_url, '/download/app/hello/1.0');

  const listed = await getJson('/api/v1/apps?q=hello&sort=newest');
  assert.equal(listed.body.total, 1);
  assert.equal(listed.body.items[0].slug, 'hello');
  assert.equal(listed.body.items[0].sha256, sha);
  assert.equal(listed.body.items[0].file_path, undefined);

  const detail = await getJson('/api/v1/apps/hello');
  assert.equal(detail.res.status, 200);
  assert.equal(detail.body.item.versions.length, 1);
  assert.equal(detail.body.item.versions[0].version, '1.0');

  const dl = await fetch(base + detail.body.item.download_url);
  assert.equal(dl.status, 200);
  assert.deepEqual(Buffer.from(await dl.arrayBuffer()), pap);

  const search = await getJson('/api/v1/search?q=hello&kind=app');
  assert.equal(search.body.total, 1);
  assert.equal(search.body.items[0].kind, 'app');
});

test('theme upload, rejection and query validation', async () => {
  const theme = Buffer.from([
    'version=1', 'name=Neon', 'author=Dev', 'description=Dark palette',
    'tags=neon, dark', 'bg=000000', 'menu_bg=000000', '',
  ].join('\n'));
  const upload = await fetch(base + '/api/v1/themes', {
    method: 'POST',
    headers: {
      Authorization: basic('dev', 'password1'),
      'Content-Type': 'application/json',
    },
    body: JSON.stringify({
      slug: 'neon',
      version: '1.0',
      data: theme.toString('base64'),
    }),
  });
  assert.equal(upload.status, 201);
  const uploaded = await upload.json();
  assert.equal(uploaded.item.kind, 'theme');

  const reject = await fetch(`${base}/api/v1/admin/items/${uploaded.item.id}/reject`, {
    method: 'POST',
    headers: {
      Authorization: basic('dev', 'password1'),
      'Content-Type': 'application/json',
    },
    body: JSON.stringify({ reason: 'Needs a preview.' }),
  });
  assert.equal(reject.status, 200);
  const rejected = await reject.json();
  assert.equal(rejected.item.status, 'rejected');
  assert.equal(rejected.item.reason, 'Needs a preview.');

  const themes = await getJson('/api/v1/themes');
  assert.equal(themes.body.total, 0);

  const badSort = await getJson('/api/v1/apps?sort=bogus');
  assert.equal(badSort.res.status, 400);
  assert.equal(badSort.body.ok, false);

  const noQuery = await getJson('/api/v1/search');
  assert.equal(noQuery.res.status, 400);

  const badMethod = await fetch(base + '/api/v1/apps', { method: 'DELETE' });
  assert.equal(badMethod.status, 405);

  const missing = await getJson('/api/v1/apps/nope');
  assert.equal(missing.res.status, 404);
});
