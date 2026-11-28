'use strict';

// Passwords, sessions and CSRF.
//
// Passwords use scrypt from node:crypto. Sessions are opaque random values in
// an HttpOnly cookie; the database only stores their sha256, so a database
// copy on its own cannot be replayed as a login.

const crypto = require('crypto');
const db = require('./db');
const cfg = require('./config');

const SCRYPT = { N: 16384, r: 8, p: 1, keylen: 64 };
const COOKIE = 'pico_s';

function scrypt(password, salt) {
  return new Promise((resolve, reject) => {
    crypto.scrypt(password, salt, SCRYPT.keylen, SCRYPT, (err, key) => {
      if (err) reject(err); else resolve(key);
    });
  });
}

async function hashPassword(password) {
  const salt = crypto.randomBytes(16);
  const key = await scrypt(password, salt);
  return `scrypt$${SCRYPT.N}$${SCRYPT.r}$${SCRYPT.p}$${salt.toString('hex')}$${key.toString('hex')}`;
}

async function verifyPassword(password, stored) {
  const parts = String(stored || '').split('$');
  if (parts.length !== 6 || parts[0] !== 'scrypt') return false;
  const N = Number(parts[1]);
  const r = Number(parts[2]);
  const p = Number(parts[3]);
  const salt = Buffer.from(parts[4], 'hex');
  const want = Buffer.from(parts[5], 'hex');
  if (!salt.length || !want.length) return false;

  const key = await new Promise((resolve, reject) => {
    crypto.scrypt(password, salt, want.length, { N, r, p }, (err, k) => {
      if (err) reject(err); else resolve(k);
    });
  }).catch(() => null);

  if (!key || key.length !== want.length) return false;
  return crypto.timingSafeEqual(key, want);
}

// Used when the username does not exist so a login attempt costs the same
// time whether or not the account is real.
const DUMMY = 'scrypt$16384$8$1$' + '00'.repeat(16) + '$' + '00'.repeat(64);
async function burnPasswordTime(password) {
  await verifyPassword(password, DUMMY);
}

function randomHex(bytes) {
  return crypto.randomBytes(bytes).toString('hex');
}

function sha256(s) {
  return crypto.createHash('sha256').update(s).digest('hex');
}

// -- cookies ---------------------------------------------------------------

function parseCookies(req) {
  const out = {};
  const raw = req.headers.cookie;
  if (!raw) return out;
  for (const part of raw.split(';')) {
    const i = part.indexOf('=');
    if (i < 0) continue;
    const k = part.slice(0, i).trim();
    if (!k) continue;
    out[k] = decodeURIComponent(part.slice(i + 1).trim());
  }
  return out;
}

function cookieHeader(name, value, maxAgeSeconds) {
  const bits = [
    `${name}=${encodeURIComponent(value)}`,
    'Path=/',
    'HttpOnly',
    'SameSite=Lax',
  ];
  if (maxAgeSeconds != null) bits.push(`Max-Age=${maxAgeSeconds}`);
  return bits.join('; ');
}

function clearCookie(name) {
  return `${name}=; Path=/; HttpOnly; SameSite=Lax; Max-Age=0`;
}

// -- sessions --------------------------------------------------------------

function currentSession(req) {
  const value = parseCookies(req)[COOKIE];
  if (!value || !/^[0-9a-f]{64}$/.test(value)) return null;
  return db.sessionById(sha256(value));
}

function startSession(userId) {
  const value = randomHex(32);
  const csrf = randomHex(24);
  const expires = Date.now() + cfg.SESSION_DAYS * 24 * 60 * 60 * 1000;
  db.createSession(sha256(value), userId, csrf, expires);
  return { value, csrf, maxAge: cfg.SESSION_DAYS * 24 * 60 * 60 };
}

function endSession(req) {
  const value = parseCookies(req)[COOKIE];
  if (value && /^[0-9a-f]{64}$/.test(value)) db.deleteSession(sha256(value));
}

function sameText(a, b) {
  const x = Buffer.from(String(a));
  const y = Buffer.from(String(b));
  if (x.length !== y.length) return false;
  return crypto.timingSafeEqual(x, y);
}

module.exports = {
  hashPassword, verifyPassword, burnPasswordTime,
  randomHex, sha256,
  parseCookies, cookieHeader, clearCookie,
  currentSession, startSession, endSession, sameText,
  COOKIE,
};
