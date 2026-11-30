'use strict';

// Runtime configuration. Everything has a sensible default so the service can
// be started with `node server.js` for development and overridden by the
// systemd unit in production.

const path = require('path');

const ROOT = path.resolve(__dirname, '..');

module.exports = {
  ROOT,

  // SQLite database, uploads and the generated public asset tree live here.
  // Never commit this directory.
  DATA_DIR: process.env.PICO_DATA_DIR || path.join(ROOT, 'data'),
  get DB_PATH() { return path.join(this.DATA_DIR, 'pico.db'); },
  get UPLOAD_DIR() { return path.join(this.DATA_DIR, 'uploads'); },
  get ASSETS_DIR() { return process.env.PICO_ASSETS_DIR || path.join(this.DATA_DIR, 'assets'); },
  get SECRET_PATH() { return path.join(this.DATA_DIR, 'session.key'); },

  PORT: Number(process.env.PICO_PORT || 8787),
  HOST: process.env.PICO_HOST || '127.0.0.1',
  BASE_URL: process.env.PICO_BASE_URL || 'https://pico.msuii.dev',

  // nginx sits in front and sets X-Forwarded-For.
  TRUST_PROXY: process.env.PICO_TRUST_PROXY === '1',

  // HMAC key for device tokens (hex). Must match g_credKey in
  // launcher/src/cred_app.cpp. Override on the server when you rotate the
  // firmware key.
  TOKEN_KEY: process.env.PICO_TOKEN_KEY
    || '1b261ddafd34fc7f05662f6a6a254ddd1cc2dd238a500860750ef829af5a4cd0',

  // The PicoPad has a 4 KB HTTP buffer including headers, so public packages
  // are stored as 3 KB chunks and the firmware pulls them one at a time.
  CHUNK_SIZE: 3072,

  MAX_UPLOAD: 2 * 1024 * 1024,
  MAX_FORM: 64 * 1024,

  SESSION_DAYS: 30,

  // Limits: [max hits, window in ms]
  LIMITS: {
    login_user: [5, 15 * 60 * 1000],
    login_ip: [20, 15 * 60 * 1000],
    register_ip: [3, 60 * 60 * 1000],
    register_token: [10, 60 * 60 * 1000],
    upload_user: [10, 24 * 60 * 60 * 1000],
    upload_ip: [30, 24 * 60 * 60 * 1000],
    api_read: [60, 60 * 1000],
    api_write: [10, 60 * 1000],
  },
};
