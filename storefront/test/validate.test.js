'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const validate = require('../lib/validate');

const TOC = 40;

// Build a .pap buffer from [{ name, data }] with a valid header.
function makePap(entries, opts = {}) {
  const version = opts.version ?? 1;
  const count = opts.count ?? entries.length;
  const magic = opts.magic ?? 'PAPP';
  const header = Buffer.alloc(12);
  header.write(magic, 0, 'latin1');
  header.writeUInt16LE(version, 4);
  header.writeUInt16LE(count, 6);

  const toc = Buffer.alloc(TOC * entries.length);
  const bodyStart = 12 + TOC * entries.length;
  let offset = bodyStart;
  entries.forEach((entry, i) => {
    const data = Buffer.isBuffer(entry.data) ? entry.data : Buffer.from(entry.data, 'latin1');
    const off = i * TOC;
    toc.write(String(entry.name).padEnd(32, '\0').slice(0, 32), off, 'latin1');
    toc.writeUInt32LE(entry.start ?? offset, off + 32);
    toc.writeUInt32LE(entry.size ?? data.length, off + 36);
    offset += data.length;
  });
  const body = Buffer.concat(entries.map((e) =>
    Buffer.isBuffer(e.data) ? e.data : Buffer.from(e.data, 'latin1')));
  return Buffer.concat([header, toc, body]);
}

function validEntries(extra = []) {
  return [
    { name: 'APP.INI', data: Buffer.from('name=Hello\nversion=1.0\nauthor=Me\n') },
    { name: 'APP.BIN', data: Buffer.alloc(128, 0x11) },
    ...extra,
  ];
}

test('parsePap accepts a well-formed package', () => {
  const pap = makePap(validEntries());
  const info = validate.parsePap(pap);
  assert.equal(info.kind, 'app');
  assert.equal(info.name, 'Hello');
  assert.equal(info.version, '1.0');
  assert.equal(info.author, 'Me');
  assert.deepEqual(info.files.map((f) => f.name), ['APP.INI', 'APP.BIN']);
});

test('parsePap rejects a bad magic', () => {
  const pap = makePap(validEntries(), { magic: 'NOPE' });
  assert.throws(() => validate.parsePap(pap), /missing PAPP header/);
});

test('parsePap rejects an unsupported version', () => {
  const pap = makePap(validEntries(), { version: 2 });
  assert.throws(() => validate.parsePap(pap), /Unsupported \.pap version 2/);
});

test('parsePap rejects a truncated table of contents', () => {
  const pap = makePap(validEntries(), { count: 3 });
  pap.writeUInt16LE(3, 6); // claim three entries, only two fit
  const truncated = pap.subarray(0, 12 + TOC * 2 - 5);
  assert.throws(() => validate.parsePap(truncated), /table of contents is truncated/);
});

test('parsePap rejects an implausible file count', () => {
  const pap = makePap(validEntries(), { count: 65 });
  assert.throws(() => validate.parsePap(pap), /implausible file count/);
});

test('parsePap rejects entry names that are dot directories', () => {
  for (const name of ['.', '..']) {
    const pap = makePap([
      { name, data: Buffer.from('x') },
      ...validEntries(),
    ]);
    assert.throws(() => validate.parsePap(pap), /Bad entry name/, name);
  }
});

test('parsePap rejects an entry past the end of the file', () => {
  const pap = makePap([
    { name: 'APP.INI', data: Buffer.from('name=x\n') },
    { name: 'APP.BIN', data: Buffer.alloc(128, 0x11), size: 9999 },
  ]);
  assert.throws(() => validate.parsePap(pap), /runs past the end/);
});

test('parsePap requires APP.INI and APP.BIN', () => {
  assert.throws(
    () => validate.parsePap(makePap([{ name: 'APP.BIN', data: Buffer.alloc(128, 1) }])),
    /no APP.INI/
  );
  assert.throws(
    () => validate.parsePap(makePap([{ name: 'APP.INI', data: Buffer.from('name=x\n') }])),
    /no APP.BIN/
  );
});

test('parsePap rejects a tiny APP.BIN', () => {
  const pap = makePap([
    { name: 'APP.INI', data: Buffer.from('name=x\n') },
    { name: 'APP.BIN', data: Buffer.alloc(16, 1) },
  ]);
  assert.throws(() => validate.parsePap(pap), /APP\.BIN looks empty/);
});

test('parseTheme accepts a small theme and extracts its name', () => {
  const info = validate.parseTheme(Buffer.from('name=Neon Nights\nbg=000000\nmenu_bg=101010\n'));
  assert.equal(info.kind, 'theme');
  assert.equal(info.name, 'Neon Nights');
  assert.deepEqual(info.files, []);
});

test('parseTheme extracts rich metadata and rejects unsupported versions', () => {
  const info = validate.parseTheme(Buffer.from([
    'version=1', 'name=Neon', 'author=PicoDeck', 'description=Cyber palette',
    'tags=neon, dark', 'min_launcher=1.0.8', 'preview=Neon preview',
    'bg=000000', 'menu_bg=000000',
  ].join('\n')));
  assert.equal(info.version, '1');
  assert.equal(info.author, 'PicoDeck');
  assert.equal(info.description, 'Cyber palette');
  assert.deepEqual(info.tags, ['neon', 'dark']);
  assert.equal(info.min_launcher, '1.0.8');
  assert.equal(info.preview, 'Neon preview');
  assert.throws(
    () => validate.parseTheme(Buffer.from('version=2\nbg=000000\nmenu_bg=000000\n')),
    /Unsupported theme version/
  );
});

test('parseTheme rejects invalid UTF-8', () => {
  assert.throws(
    () => validate.parseTheme(Buffer.from([0x6e, 0x3d, 0x31, 0x0a, 0xff, 0xfe])),
    /not valid UTF-8/
  );
});

test('parseTheme rejects control characters', () => {
  assert.throws(
    () => validate.parseTheme(Buffer.from('bg=000000\nname=a\u0007b\n')),
    /control characters/
  );
});

test('parseTheme rejects oversized files', () => {
  const big = Buffer.alloc(64 * 1024 + 1, 0x61);
  assert.throws(() => validate.parseTheme(big), /too large/);
});

test('parseTheme rejects files with no settings', () => {
  assert.throws(() => validate.parseTheme(Buffer.from('# just a comment\n')), /no key=value/);
});

test('slugs, versions and usernames are validated', () => {
  assert.equal(validate.validSlug('app', 'hello'), true);
  assert.equal(validate.validSlug('app', 'hi-world'), true);
  assert.equal(validate.validSlug('app', 'hi_w0rld'), true);
  assert.equal(validate.validSlug('app', 'toolongslug'), false);
  assert.equal(validate.validSlug('app', '../etc'), false);
  assert.equal(validate.validSlug('theme', 'neon'), true);

  assert.equal(validate.validVersion('1.2.3'), true);
  assert.equal(validate.validVersion('1/2'), false);
  assert.equal(validate.validVersion(''), false);

  assert.equal(validate.validUsername('alice'), true);
  assert.equal(validate.validUsername('ab'), false);
  assert.equal(validate.validUsername('alice/bob'), false);
});

test('developer tokens accept the PICO-DEV prefix', () => {
  const t = 'PICO-DEV-01234567-89ABCDEF-6A3C5D1C-207D9D75';
  assert.equal(validate.validToken(t), true);
  assert.equal(validate.normalizeToken(t), '0123456789ABCDEF6A3C5D1C207D9D75');
  assert.equal(validate.normalizeToken('PICO-DEV-abcd-efgh'), 'ABCDEFGH');
  assert.equal(validate.validToken('short'), false);
  assert.equal(validate.validToken(t.replace('207D9D75', '207D9D7')), false);
});

test('oneLine strips pipes and collapses whitespace', () => {
  assert.equal(validate.oneLine('  a | b\n\t c  ', 40), 'a b c');
  assert.equal(validate.oneLine('x'.repeat(50), 5), 'xxxxx');
  assert.equal(validate.oneLine(null, 10), '');
});
