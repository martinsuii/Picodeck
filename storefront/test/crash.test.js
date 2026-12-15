'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const { decodeCrash } = require('../lib/crash');

function b64url(buf) {
  return Buffer.from(buf).toString('base64').replace(/\+/g, '-').replace(/\//g, '_').replace(/=+$/, '');
}

test('decodes launcher crash payloads with version and all registers', () => {
  const b = Buffer.alloc(50);
  b[0] = 0x4c; // L
  b[1] = 1; b[2] = 0; b[3] = 9;
  b.writeUInt16LE(3, 4);
  b.writeUInt32LE(0x10001234, 6);
  b.writeUInt32LE(0x00020000, 10);
  b.writeUInt32LE(0x40000000, 14);
  for (let i = 3; i < 11; i++) b.writeUInt32LE(0x10 + i, 6 + i * 4);
  const r = decodeCrash(b64url(b));
  assert.equal(r.ok, true);
  assert.equal(r.type, 'launcher');
  assert.match(r.text, /^PicoDeck launcher crash\nVersion: 1\.0\.9\nIRQ: 0x03\nPC: 0x10001234\n/);
  assert.match(r.text, /CFSR: 0x00020000/);
  assert.match(r.text, /SP: 0x0000001A/);
});

test('decodes app crash payloads with custom lines', () => {
  const b = Buffer.alloc(13 + 40);
  b[0] = 0x41; // A
  Buffer.from('hello').copy(b, 1);
  b.writeUInt32LE(0xdeadbeef, 9);
  Buffer.from('Custom title\x1fLine one\x1fLine two').copy(b, 13);
  const r = decodeCrash(b64url(b));
  assert.equal(r.ok, true);
  assert.equal(r.type, 'app');
  assert.match(r.text, /App: hello/);
  assert.match(r.text, /Code: 0xDEADBEEF/);
  assert.match(r.text, /Custom title\nLine one\nLine two/);
});

test('decodes app fault and WiFi payloads', () => {
  const f = Buffer.alloc(55);
  f[0] = 0x46; // F
  Buffer.from('myapp').copy(f, 1);
  f.writeUInt16LE(6, 9);
  f.writeUInt32LE(0x20000100, 11);
  const rf = decodeCrash(b64url(f));
  assert.equal(rf.ok, true);
  assert.equal(rf.type, 'app-fault');
  assert.match(rf.text, /App: myapp\nIRQ: 0x06\nPC: 0x20000100/);

  const w = Buffer.alloc(3);
  w[0] = 0x57; // W
  w.writeUInt16LE(5, 1);
  const rw = decodeCrash(b64url(w));
  assert.equal(rw.ok, true);
  assert.equal(rw.type, 'wifi');
  assert.match(rw.text, /Stage: 0x05/);
});

test('rejects malformed payloads', () => {
  assert.equal(decodeCrash('not base64!').ok, false);
  assert.equal(decodeCrash(b64url(Buffer.from('Z'))).ok, false);
  assert.equal(decodeCrash(b64url(Buffer.from('L'))).ok, false);
});
