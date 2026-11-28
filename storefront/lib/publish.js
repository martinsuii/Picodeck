'use strict';

// Publishes approved packages into the static tree nginx serves.
//
// Layout (served at http://pico.msuii.dev/assets/...):
//
//   apps/index.txt
//   apps/<slug>/<version>/<slug>.pap          full file, for browsers
//   apps/<slug>/<version>/<slug>.pap.000     3 KB chunks, for the PicoPad
//   themes/index.txt
//   themes/<slug>/<version>/<slug>.thm
//   themes/<slug>/<version>/<slug>.thm.000
//
// index.txt keeps the original five-field format so PicoDeck 1.0.0 (which
// hardcodes the old host) keeps working when the same tree is also exposed
// under assets.msuii.dev/picopadapps/.

const fs = require('fs');
const path = require('path');
const db = require('./db');
const cfg = require('./config');
const { oneLine } = require('./validate');

const KIND_DIR = { app: 'apps', theme: 'themes' };
const EXT = { app: 'pap', theme: 'thm' };
const BASE_URL = 'http://pico.msuii.dev/assets';

function kindDir(kind) { return KIND_DIR[kind] || null; }

function itemUrl(item) {
  const ext = EXT[item.kind];
  return `${item.slug}/${item.version}/${item.slug}.${ext}`;
}

function chunkPath(root, item, n) {
  const ext = EXT[item.kind];
  return path.join(root, `${item.slug}.${ext}.${String(n).padStart(3, '0')}`);
}

// Write the full file plus its 3 KB chunks, idempotently.
function publishItem(item) {
  const dir = path.join(cfg.ASSETS_DIR, kindDir(item.kind), item.slug, item.version);
  fs.mkdirSync(dir, { recursive: true });

  const full = path.join(dir, `${item.slug}.${EXT[item.kind]}`);
  const data = fs.readFileSync(item.file_path);

  // Compare content, not just size: a re-approval of the same version can
  // change bytes while keeping the length, and the device must not keep
  // downloading a stale package/chunk.
  if (!fs.existsSync(full) || !fs.readFileSync(full).equals(data)) {
    fs.writeFileSync(full, data);
  }

  const total = Math.ceil(data.length / cfg.CHUNK_SIZE);
  for (let n = 0; n < total; n++) {
    const dest = chunkPath(dir, item, n);
    const slice = data.subarray(n * cfg.CHUNK_SIZE, (n + 1) * cfg.CHUNK_SIZE);
    if (fs.existsSync(dest) && fs.readFileSync(dest).equals(slice)) continue;
    fs.writeFileSync(dest, slice);
  }

  // Remove leftover chunks from a previous, larger file at the same path.
  for (let n = total; n < total + 32; n++) {
    const stale = chunkPath(dir, item, n);
    if (fs.existsSync(stale)) fs.unlinkSync(stale); else break;
  }

  return { dir, full, chunks: total };
}

function indexText(items) {
  const lines = ['# id|version|size|url|name'];
  for (const it of items) {
    const name = oneLine(it.name || it.slug, 40);
    lines.push([it.slug, it.version, it.size, itemUrl(it), name].join('|'));
  }
  return lines.join('\n') + '\n';
}

function writeIndex(kind, items) {
  const dir = path.join(cfg.ASSETS_DIR, kindDir(kind));
  fs.mkdirSync(dir, { recursive: true });
  const dest = path.join(dir, 'index.txt');
  const tmp = dest + '.tmp';
  fs.writeFileSync(tmp, indexText(items));
  fs.renameSync(tmp, dest);
}

// Drop directories for packages that are no longer approved.
function pruneTree(kind, approved) {
  const root = path.join(cfg.ASSETS_DIR, kindDir(kind));
  if (!fs.existsSync(root)) return;

  const keep = new Map();
  for (const it of approved) {
    if (!keep.has(it.slug)) keep.set(it.slug, new Set());
    keep.get(it.slug).add(it.version);
  }

  for (const slug of fs.readdirSync(root)) {
    if (slug === 'index.txt' || slug === 'index.txt.tmp') continue;
    const slugDir = path.join(root, slug);
    if (!fs.statSync(slugDir).isDirectory()) continue;
    if (!keep.has(slug)) {
      fs.rmSync(slugDir, { recursive: true, force: true });
      continue;
    }
    for (const version of fs.readdirSync(slugDir)) {
      if (!keep.get(slug).has(version)) {
        fs.rmSync(path.join(slugDir, version), { recursive: true, force: true });
      }
    }
  }
}

// Rebuild the whole public tree from the database. Safe to call often.
function publishAll() {
  const report = { apps: 0, themes: 0, errors: [] };

  for (const kind of ['app', 'theme']) {
    const approved = db.approvedLatest(kind);
    const all = [];
    // Include every approved version, not just the newest, so old firmware
    // links and version pins keep working.
    for (const latest of approved) {
      for (const v of db.versionsOf(kind, latest.slug)) all.push(v);
    }
    for (const it of all) {
      try {
        publishItem(it);
        report[kind === 'app' ? 'apps' : 'themes']++;
      } catch (err) {
        report.errors.push(`${kind}/${it.slug}/${it.version}: ${err.message}`);
      }
    }
    writeIndex(kind, approved);
    pruneTree(kind, approved);
  }

  return report;
}

module.exports = { publishAll, publishItem, itemUrl, indexText, BASE_URL };
