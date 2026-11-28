'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('fs');
const os = require('os');
const path = require('path');

const assets = fs.mkdtempSync(path.join(os.tmpdir(), 'pico-assets-'));
process.env.PICO_ASSETS_DIR = assets;
process.env.PICO_DATA_DIR = path.join(assets, '..', 'pico-data');

const cfg = require('../lib/config');
const publish = require('../lib/publish');

test.after(() => fs.rmSync(assets, { recursive: true, force: true }));

function writeSource(name, size) {
  const p = path.join(assets, name);
  const data = Buffer.alloc(size);
  for (let i = 0; i < size; i++) data[i] = i % 251;
  fs.writeFileSync(p, data);
  return { path: p, data };
}

test('publishItem writes the full file and 3 KB chunks', () => {
  const { path: file, data } = writeSource('hello.pap', 7000);
  const item = { kind: 'app', slug: 'hello', version: '1.0', file_path: file, size: data.length };

  const report = publish.publishItem(item);
  assert.equal(report.chunks, 3);

  const dir = path.join(assets, 'apps', 'hello', '1.0');
  const full = fs.readFileSync(path.join(dir, 'hello.pap'));
  assert.deepEqual(full, data);

  const parts = [0, 1, 2].map((n) => fs.readFileSync(path.join(dir, `hello.pap.${String(n).padStart(3, '0')}`)));
  assert.deepEqual(Buffer.concat(parts), data);
  assert.equal(parts[0].length, cfg.CHUNK_SIZE);
  assert.equal(parts[1].length, cfg.CHUNK_SIZE);
  assert.equal(parts[2].length, 7000 - 2 * cfg.CHUNK_SIZE);
});

test('publishItem removes stale chunks when a version shrinks', () => {
  const big = writeSource('big.pap', 8000);
  const item = { kind: 'app', slug: 'shrink', version: '1.0', file_path: big.path, size: 8000 };
  assert.equal(publish.publishItem(item).chunks, 3);

  const small = writeSource('small.pap', 1000);
  item.file_path = small.path;
  item.size = 1000;
  assert.equal(publish.publishItem(item).chunks, 1);

  const dir = path.join(assets, 'apps', 'shrink', '1.0');
  assert.equal(fs.readFileSync(path.join(dir, 'shrink.pap.000')).length, 1000);
  assert.equal(fs.existsSync(path.join(dir, 'shrink.pap.001')), false);
  assert.equal(fs.existsSync(path.join(dir, 'shrink.pap.002')), false);
});

test('republishing same-size content replaces the full file and chunks', () => {
  const first = writeSource('same.pap', 4000);
  const item = { kind: 'app', slug: 'same', version: '1.0', file_path: first.path, size: 4000 };
  publish.publishItem(item);

  // Same length, different bytes: size-only comparisons would keep the old
  // package, which is exactly the stale-download failure this guards against.
  const second = Buffer.from(first.data);
  second[0] ^= 0xff;
  second[3999] ^= 0xff;
  const secondPath = path.join(assets, 'same2.pap');
  fs.writeFileSync(secondPath, second);
  item.file_path = secondPath;
  publish.publishItem(item);

  const dir = path.join(assets, 'apps', 'same', '1.0');
  assert.deepEqual(fs.readFileSync(path.join(dir, 'same.pap')), second);
  const parts = [0, 1].map((n) => fs.readFileSync(path.join(dir, `same.pap.${String(n).padStart(3, '0')}`)));
  assert.deepEqual(Buffer.concat(parts), second);
});

test('indexText uses the documented five-field format', () => {
  const text = publish.indexText([
    { kind: 'app', slug: 'hello', version: '1.0', size: 7000, name: 'Hello | World' },
  ]);
  const lines = text.trim().split('\n');
  assert.equal(lines[0], '# id|version|size|url|name');
  assert.equal(lines[1], 'hello|1.0|7000|hello/1.0/hello.pap|Hello World');
});

test('itemUrl points at the full file, not a chunk', () => {
  assert.equal(
    publish.itemUrl({ kind: 'app', slug: 'hello', version: '1.0' }),
    'hello/1.0/hello.pap'
  );
  assert.equal(
    publish.itemUrl({ kind: 'theme', slug: 'neon', version: '2' }),
    'neon/2/neon.thm'
  );
});
