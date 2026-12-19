'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('fs');
const os = require('os');
const path = require('path');
const crypto = require('crypto');

const assets = fs.mkdtempSync(path.join(os.tmpdir(), 'pico-ota-'));
process.env.PICO_ASSETS_DIR = assets;
process.env.PICO_DATA_DIR = path.join(assets, '..', 'pico-data');

const cfg = require('../lib/config');
const ota = require('../lib/ota');

test.after(() => fs.rmSync(assets, { recursive: true, force: true }));

test('parseLatest picks the launcher update UF2', () => {
  const info = ota.parseLatest({
    tag_name: 'v1.0.6',
    assets: [
      { name: 'PicoDeckCompanion-1.0.6-x64.exe', browser_download_url: 'https://x/a.exe', size: 10 },
      { name: 'PicoDeck-1.0.6-update.uf2', browser_download_url: 'https://x/update.uf2', size: 123 },
      { name: 'PicoDeck-1.0.6-install.uf2', browser_download_url: 'https://x/install.uf2', size: 456 },
    ],
  });
  assert.equal(info.version, '1.0.6');
  assert.equal(info.assetName, 'PicoDeck-1.0.6-update.uf2');
  assert.equal(info.url, 'https://x/update.uf2');
});

test('publishUpdate writes index, chunks and latest.json', () => {
  const data = Buffer.alloc(7000, 0xA5);
  const out = ota.publishUpdate('1.2.3', data);

  const dir = ota.updatesDir();
  assert.equal(fs.readFileSync(path.join(dir, 'launcher-1.2.3.uf2')).length, 7000);
  const chunks = [0, 1, 2].map((n) =>
    fs.readFileSync(path.join(dir, `launcher-1.2.3.uf2.${String(n).padStart(3, '0')}`)));
  assert.deepEqual(Buffer.concat(chunks), data);
  assert.equal(chunks[0].length, cfg.CHUNK_SIZE);
  assert.equal(chunks[2].length, 7000 - 2 * cfg.CHUNK_SIZE);
  assert.equal(out.sha256, crypto.createHash('sha256').update(data).digest('hex'));

  const index = fs.readFileSync(path.join(dir, 'index.txt'), 'utf8');
  assert.match(index, /launcher\|1\.2\.3\|7000\|launcher-1\.2\.3\.uf2\|PicoDeck 1\.2\.3/);

  const manifest = JSON.parse(fs.readFileSync(path.join(dir, 'latest.json'), 'utf8'));
  assert.equal(manifest.version, '1.2.3');
  assert.equal(manifest.size, 7000);
  assert.equal(manifest.chunks, 3);
});

test('publishUpdate removes stale chunks when the image shrinks', () => {
  ota.publishUpdate('9.9.1', Buffer.alloc(8000, 1));
  ota.publishUpdate('9.9.1', Buffer.alloc(1000, 2));
  const dir = ota.updatesDir();
  assert.equal(fs.readFileSync(path.join(dir, 'launcher-9.9.1.uf2.000')).length, 1000);
  assert.equal(fs.existsSync(path.join(dir, 'launcher-9.9.1.uf2.001')), false);
});

test('refreshOta mirrors the release and caches by version+size', async () => {
  const data = Buffer.alloc(4000, 0x5A);
  const calls = [];
  const fetchImpl = async (url) => {
    calls.push(String(url));
    if (String(url).includes('/releases/latest')) {
      return {
        ok: true,
        async json() {
          return {
            tag_name: 'v2.0.0',
            assets: [{
              name: 'PicoDeck-2.0.0-update.uf2',
              browser_download_url: 'https://example.invalid/update.uf2',
              size: data.length,
            }],
          };
        },
      };
    }
    if (String(url) === 'https://example.invalid/update.uf2') {
      return {
        ok: true,
        async arrayBuffer() {
          return data.buffer.slice(data.byteOffset, data.byteOffset + data.byteLength);
        },
      };
    }
    return { ok: false, status: 404 };
  };

  const first = await ota.refreshOta(fetchImpl);
  assert.equal(first.version, '2.0.0');
  assert.equal(calls.length, 2);
  assert.equal(fs.readFileSync(path.join(ota.updatesDir(), 'launcher-2.0.0.uf2')).length, 4000);

  const second = await ota.refreshOta(fetchImpl);
  assert.equal(second.version, '2.0.0');
  assert.equal(calls.length, 3, 'second refresh only hits the API, not the asset URL');
});
