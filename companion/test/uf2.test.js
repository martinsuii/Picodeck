'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const uf2 = require('../lib/uf2');

const MAGIC0 = 0x0a324655;
const MAGIC1 = 0x9e5d5157;
const MAGIC_END = 0x0ab16f30;
const RP2040 = 0xe48bff56;

function block({
  addr = 0x10000000,
  payload = Buffer.alloc(256, 0xaa),
  payloadSize,
  number = 0,
  total = 1,
  family = RP2040,
  flags = 0x2000,
  magic0 = MAGIC0,
  magic1 = MAGIC1,
  magicEnd = MAGIC_END,
} = {}) {
  const buf = Buffer.alloc(512);
  const ps = payloadSize ?? payload.length;
  buf.writeUInt32LE(magic0, 0);
  buf.writeUInt32LE(magic1, 4);
  buf.writeUInt32LE(flags, 8);
  buf.writeUInt32LE(addr, 12);
  buf.writeUInt32LE(ps, 16);
  buf.writeUInt32LE(number, 20);
  buf.writeUInt32LE(total, 24);
  if (flags & 0x2000) buf.writeUInt32LE(family, 28);
  payload.copy(buf, 32, 0, Math.min(ps, payload.length));
  buf.writeUInt32LE(magicEnd, 508);
  return buf;
}

function file(blocks) {
  return Buffer.concat(blocks);
}

test('inspect reports a valid linear image', () => {
  const report = uf2.inspect(file([
    block({ addr: 0x10000000, number: 0, total: 2 }),
    block({ addr: 0x10000100, number: 1, total: 2 }),
  ]));
  assert.equal(report.valid, true);
  assert.equal(report.status, 'OK');
  assert.equal(report.blocks, 2);
  assert.equal(report.declared, 2);
  assert.equal(report.family, RP2040);
  assert.equal(report.familyName, 'RP2040');
  assert.equal(report.start, 0x10000000);
  assert.equal(report.end, 0x10000200);
  assert.equal(report.gaps, 0);
  assert.equal(report.overlaps, 0);
  assert.equal(report.linear, true);
  assert.deepEqual(report.problems, []);
});

test('address gaps are normal', () => {
  const report = uf2.inspect(file([
    block({ addr: 0x10000000, number: 0, total: 2 }),
    block({ addr: 0x100E0000, number: 1, total: 2 }),
  ]));
  assert.equal(report.gaps, 1);
  assert.equal(report.linear, true);
  assert.equal(report.status, 'OK');
});

test('descending addresses are flagged', () => {
  const report = uf2.inspect(file([
    block({ addr: 0x100E0000, number: 0, total: 2 }),
    block({ addr: 0x10000000, number: 1, total: 2 }),
  ]));
  assert.equal(report.linear, false);
  assert.equal(report.overlaps, 1);
  assert.equal(report.status, 'CHECK');
  assert.match(report.problems.join('\n'), /not in ascending address order/);
});

test('a corrupt trailing block is counted', () => {
  const report = uf2.inspect(file([
    block({ number: 0, total: 2 }),
    block({ number: 1, total: 2, magicEnd: 0 }),
  ]));
  assert.equal(report.blocks, 1);
  assert.equal(report.badBlocks, 1);
  assert.equal(report.status, 'CHECK');
  assert.match(report.problems.join('\n'), /corrupt or inconsistent/);
});

test('an empty file is invalid', () => {
  const report = uf2.inspect(Buffer.alloc(0));
  assert.equal(report.valid, false);
  assert.equal(report.status, 'CHECK');
  assert.match(report.problems.join('\n'), /No valid 512-byte UF2 block/);
});

test('a non-UF2 prelude is tolerated', () => {
  const report = uf2.inspect(file([
    Buffer.alloc(512, 0),
    block({ number: 0, total: 1 }),
  ]));
  assert.equal(report.valid, true);
  assert.equal(report.blocks, 1);
  assert.equal(report.status, 'OK');
});

test('inconsistent payload sizes and totals are flagged', () => {
  const report = uf2.inspect(file([
    block({ number: 0, total: 2 }),
    block({
      addr: 0x10000100,
      number: 1,
      total: 3,
      payload: Buffer.alloc(128, 0xbb),
      payloadSize: 128,
    }),
  ]));
  assert.equal(report.badBlocks, 2);
  assert.equal(report.status, 'CHECK');
});

test('the AMTV version tag is extracted across blocks', () => {
  const payload = Buffer.alloc(256, 0xaa);
  payload.write('AMTV1.2.3', 4, 'latin1');
  const report = uf2.inspect(file([block({ payload })]));
  assert.equal(report.version, '1.2.3');
});

test('familyName maps known and unknown families', () => {
  assert.equal(uf2.familyName(0), 'none');
  assert.equal(uf2.familyName(RP2040), 'RP2040');
  assert.equal(uf2.familyName(0xe48bff59), 'RP2350 ARM-S');
  assert.equal(uf2.familyName(0xe48bff5a), 'RP2350 RISC-V');
  assert.equal(uf2.familyName(0x12345678), '0x12345678');
});

test('hex32 formats addresses', () => {
  assert.equal(uf2.hex32(0x100E0000), '0x100E0000');
  assert.equal(uf2.hex32(1), '0x00000001');
});
