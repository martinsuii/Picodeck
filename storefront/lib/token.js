'use strict';

// Device registration tokens.
//
// Layout (normalized, no dashes): 32 hex digits = 16 hex nonce + 16 hex MAC.
//
//     nonce = 8 random bytes from the device (hardware RNG where available)
//     MAC   = first 8 bytes of HMAC-SHA256(key, "picodev1:" || nonce)
//
// The firmware embeds the same key (g_credKey in launcher/src/cred_app.cpp),
// so the server can reject anything that was not produced by a device without
// keeping a list of pre-issued tokens. The MAC is truncated to 64 bits, which
// together with the per-IP rate limits makes blind forgery impractical; it is
// not a substitute for a per-device private key.

const crypto = require('crypto');
const cfg = require('./config');

const PREFIX = Buffer.from('picodev1:', 'latin1');
const NONCE_HEX = 16;
const MAC_HEX = 16;
const TOKEN_HEX = NONCE_HEX + MAC_HEX;

function key() {
  const k = Buffer.from(String(cfg.TOKEN_KEY || ''), 'hex');
  if (k.length !== 32) throw new Error('PICO_TOKEN_KEY must be 32 bytes of hex');
  return k;
}

function macFor(nonce) {
  return crypto.createHmac('sha256', key())
    .update(PREFIX)
    .update(nonce)
    .digest()
    .subarray(0, MAC_HEX / 2);
}

// Accepts the normalized form (32 hex digits). Returns
//   { ok: true, token, nonce }  or  { ok: false, reason }
function verify(value) {
  const t = String(value || '').toUpperCase();
  if (!/^[0-9A-F]{32}$/.test(t)) return { ok: false, reason: 'format' };

  const nonce = Buffer.from(t.slice(0, NONCE_HEX), 'hex');
  const got = Buffer.from(t.slice(NONCE_HEX), 'hex');
  const want = macFor(nonce);

  if (got.length !== want.length || !crypto.timingSafeEqual(got, want)) {
    return { ok: false, reason: 'mac' };
  }
  return { ok: true, token: t, nonce: t.slice(0, NONCE_HEX) };
}

// Format a normalized token the way the device displays it:
//   PICO-DEV-XXXXXXXX-XXXXXXXX-XXXXXXXX-XXXXXXXX
function display(token) {
  const t = String(token || '').toUpperCase().replace(/-/g, '');
  if (!/^[0-9A-F]{32}$/.test(t)) throw new Error('bad token');
  const groups = t.match(/.{8}/g);
  return 'PICO-DEV-' + groups.join('-');
}

// Test/deployment helper. Pass a 16-hex-digit nonce to make a reproducible
// token, or omit it for a random one.
function mint(nonceHex) {
  let nonce;
  if (nonceHex == null) nonce = crypto.randomBytes(8);
  else {
    nonce = Buffer.from(String(nonceHex), 'hex');
    if (nonce.length !== 8) throw new Error('nonce must be 16 hex digits');
  }
  const mac = macFor(nonce);
  return display(nonce.toString('hex') + mac.toString('hex'));
}

module.exports = { verify, mint, display, TOKEN_HEX };
