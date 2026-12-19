'use strict';

// OTA update mirror.
//
// Pulls the newest PicoDeck launcher UF2 from GitHub Releases and publishes it
// under the static /assets/ tree as a plain-HTTP index + 3 KB chunks, matching
// the format the device's store client already understands:
//
//   assets/updates/index.txt
//   assets/updates/launcher-<version>.uf2
//   assets/updates/launcher-<version>.uf2.000
//   assets/updates/latest.json
//
// nginx serves /assets/ over plain HTTP on port 80; the PicoPad has no TLS.

const fs = require('fs');
const path = require('path');
const crypto = require('crypto');
const cfg = require('./config');
const { oneLine } = require('./validate');

const REPO = process.env.PICO_OTA_REPO || 'martinsuii/Picodeck';
const REFRESH_MS = Number(process.env.PICO_OTA_REFRESH_MS || 15 * 60 * 1000);
const DIR_NAME = 'updates';

function updatesDir() {
  return path.join(cfg.ASSETS_DIR, DIR_NAME);
}

function writeAtomic(file, data) {
  const tmp = `${file}.tmp-${process.pid}`;
  fs.writeFileSync(tmp, data);
  fs.renameSync(tmp, file);
}

function sameBytes(file, data) {
  try {
    const cur = fs.readFileSync(file);
    return cur.length === data.length && cur.equals(data);
  } catch (_) {
    return false;
  }
}

// Pick the launcher update UF2 from a GitHub release payload.
function parseLatest(release) {
  if (!release || !release.tag_name) throw new Error('release has no tag_name');
  const version = String(release.tag_name).replace(/^v/i, '');
  if (!/^[0-9A-Za-z._-]+$/.test(version)) throw new Error('bad release version');

  const assets = Array.isArray(release.assets) ? release.assets : [];
  const exact = new RegExp(`^PicoDeck-${version.replace(/[.*+?^${}()|[\]\\]/g, '\\$&')}-update\\.uf2$`, 'i');
  const asset = assets.find((a) => exact.test(String(a.name || '')))
    || assets.find((a) => /^PicoDeck-.+-update\.uf2$/i.test(String(a.name || '')));
  if (!asset || !asset.browser_download_url) throw new Error('release has no update UF2 asset');

  return {
    version,
    tag: release.tag_name,
    assetName: asset.name,
    url: asset.browser_download_url,
    size: Number(asset.size || 0),
  };
}

// Write the full UF2, its 3 KB chunks, index.txt and latest.json.
function publishUpdate(version, data) {
  if (!Buffer.isBuffer(data) || data.length === 0) throw new Error('empty update');
  const dir = updatesDir();
  fs.mkdirSync(dir, { recursive: true });

  const fileName = `launcher-${version}.uf2`;
  const full = path.join(dir, fileName);
  if (!sameBytes(full, data)) writeAtomic(full, data);

  const total = Math.ceil(data.length / cfg.CHUNK_SIZE);
  for (let n = 0; n < total; n++) {
    const chunkFile = path.join(dir, `${fileName}.${String(n).padStart(3, '0')}`);
    const slice = data.subarray(n * cfg.CHUNK_SIZE, (n + 1) * cfg.CHUNK_SIZE);
    if (!sameBytes(chunkFile, slice)) writeAtomic(chunkFile, slice);
  }
  for (let n = total; n < total + 32; n++) {
    const stale = path.join(dir, `${fileName}.${String(n).padStart(3, '0')}`);
    if (fs.existsSync(stale)) fs.unlinkSync(stale);
    else break;
  }

  const name = oneLine(`PicoDeck ${version}`, 40);
  const index = [
    '# id|version|size|url|name',
    ['launcher', version, data.length, fileName, name].join('|'),
    '',
  ].join('\n');
  writeAtomic(path.join(dir, 'index.txt'), index);

  const sha256 = crypto.createHash('sha256').update(data).digest('hex');
  const base = String(cfg.BASE_URL || '').replace(/\/+$/, '');
  const manifest = {
    version,
    size: data.length,
    sha256,
    file: fileName,
    url: `${base}/assets/updates/${fileName}`,
    chunks: total,
    chunk_size: cfg.CHUNK_SIZE,
    generated_at: new Date().toISOString(),
  };
  writeAtomic(path.join(dir, 'latest.json'), JSON.stringify(manifest, null, 2) + '\n');

  return { ...manifest, dir };
}

function currentManifest() {
  try {
    return JSON.parse(fs.readFileSync(path.join(updatesDir(), 'latest.json'), 'utf8'));
  } catch (_) {
    return null;
  }
}

let inFlight = false;

async function refreshOta(fetchImpl = globalThis.fetch) {
  if (inFlight) return null;
  inFlight = true;
  try {
    const headers = {
      'User-Agent': 'picodeck-storefront',
      Accept: 'application/vnd.github+json',
    };
    if (process.env.GITHUB_TOKEN) headers.Authorization = `Bearer ${process.env.GITHUB_TOKEN}`;

    const api = `https://api.github.com/repos/${REPO}/releases/latest`;
    const res = await fetchImpl(api, { headers });
    if (!res.ok) throw new Error(`GitHub API ${res.status}`);
    const release = await res.json();
    const info = parseLatest(release);

    const cur = currentManifest();
    const full = path.join(updatesDir(), `launcher-${info.version}.uf2`);
    if (cur && cur.version === info.version && cur.size === info.size && fs.existsSync(full)) {
      return cur; // already mirrored
    }

    const dl = await fetchImpl(info.url, {
      headers: { 'User-Agent': 'picodeck-storefront' },
      redirect: 'follow',
    });
    if (!dl.ok) throw new Error(`asset download ${dl.status}`);
    const buf = Buffer.from(await dl.arrayBuffer());
    if (info.size && buf.length !== info.size) {
      throw new Error(`asset size ${buf.length} != ${info.size}`);
    }
    return publishUpdate(info.version, buf);
  } finally {
    inFlight = false;
  }
}

function start() {
  const tick = () => {
    refreshOta().catch((err) => console.error('ota:', err.message));
  };
  tick();
  setInterval(tick, REFRESH_MS).unref();
}

module.exports = {
  REPO,
  REFRESH_MS,
  updatesDir,
  parseLatest,
  publishUpdate,
  refreshOta,
  start,
};
