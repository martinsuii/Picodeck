'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('fs');
const os = require('os');
const path = require('path');

const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'pico-db-'));
process.env.PICO_DATA_DIR = dir;

const db = require('../lib/db');

test.after(() => fs.rmSync(dir, { recursive: true, force: true }));

const TOKEN = 'A'.repeat(32);

test('a token can only be claimed once', () => {
  const first = db.createUserWithToken('alice', 'hash', TOKEN);
  assert.equal(first.ok, true);
  assert.ok(first.userId > 0);

  const again = db.createUserWithToken('bob', 'hash', TOKEN);
  assert.deepEqual(again, { ok: false, reason: 'used' });

  assert.equal(db.userByName('bob'), null);
  assert.equal(db.tokenByValue(TOKEN).used_by, first.userId);
});

test('a duplicate username does not consume the token', () => {
  const token = 'B'.repeat(32);
  assert.equal(db.createUserWithToken('alice', 'hash', token).ok, false);

  const ok = db.createUserWithToken('carol', 'hash', token);
  assert.equal(ok.ok, true);
});
