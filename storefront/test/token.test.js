'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');

const devtoken = require('../lib/token');
const validate = require('../lib/validate');

test('minted tokens follow the documented format', () => {
  assert.equal(
    devtoken.mint('0000000000000000'),
    'PICO-DEV-00000000-00000000-AC4CD4B5-DD684B98'
  );
  assert.equal(
    devtoken.mint('0123456789abcdef'),
    'PICO-DEV-01234567-89ABCDEF-6A3C5D1C-207D9D75'
  );
});

test('verify accepts a minted token after normalization', () => {
  const minted = devtoken.mint('0123456789abcdef');
  assert.equal(validate.validToken(minted), true);

  const normalized = validate.normalizeToken(minted);
  assert.equal(normalized, '0123456789ABCDEF6A3C5D1C207D9D75');

  const r = devtoken.verify(normalized);
  assert.equal(r.ok, true);
  assert.equal(r.nonce, '0123456789ABCDEF');
});

test('verify rejects tampered, truncated and malformed tokens', () => {
  const normalized = validate.normalizeToken(devtoken.mint('0123456789abcdef'));

  // Flip the last MAC digit.
  const tampered = normalized.slice(0, -1) + (normalized.endsWith('0') ? '1' : '0');
  assert.equal(devtoken.verify(tampered).ok, false);

  // Change the nonce but keep the MAC.
  const wrongNonce = 'FEDCBA9876543210' + normalized.slice(16);
  assert.equal(devtoken.verify(wrongNonce).ok, false);

  // Random 32 hex digits: probability 2^-64 of passing.
  assert.equal(devtoken.verify('A'.repeat(32)).ok, false);

  assert.equal(devtoken.verify('').ok, false);
  assert.equal(devtoken.verify('short').ok, false);
  assert.equal(devtoken.verify('G'.repeat(32)).ok, false);
  assert.equal(validate.validToken('PICO-DEV-ABCD-EFGH-IJKL-MNOP'), false);
});
