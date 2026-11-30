'use strict';

// SQLite storage. Uses the built-in node:sqlite module (Node >= 22.5) so the
// service has no npm dependencies at all.

const fs = require('fs');
const { DatabaseSync } = require('node:sqlite');
const cfg = require('./config');

let db = null;

const SCHEMA = `
PRAGMA journal_mode = WAL;
PRAGMA foreign_keys = ON;
PRAGMA busy_timeout = 5000;

CREATE TABLE IF NOT EXISTS users (
  id          INTEGER PRIMARY KEY AUTOINCREMENT,
  username    TEXT NOT NULL UNIQUE COLLATE NOCASE,
  pass_hash   TEXT NOT NULL,
  role        TEXT NOT NULL DEFAULT 'developer'
                CHECK (role IN ('admin', 'reviewer', 'developer')),
  created_at  INTEGER NOT NULL
);

CREATE TABLE IF NOT EXISTS sessions (
  id          TEXT PRIMARY KEY,          -- sha256 of the cookie value
  user_id     INTEGER NOT NULL REFERENCES users(id) ON DELETE CASCADE,
  csrf        TEXT NOT NULL,
  created_at  INTEGER NOT NULL,
  expires_at  INTEGER NOT NULL
);

CREATE TABLE IF NOT EXISTS tokens (
  id          INTEGER PRIMARY KEY AUTOINCREMENT,
  token       TEXT NOT NULL UNIQUE COLLATE NOCASE,
  created_at  INTEGER NOT NULL,
  used_by     INTEGER REFERENCES users(id) ON DELETE SET NULL,
  used_at     INTEGER,
  fails       INTEGER NOT NULL DEFAULT 0
);

CREATE TABLE IF NOT EXISTS items (
  id          INTEGER PRIMARY KEY AUTOINCREMENT,
  kind        TEXT NOT NULL CHECK (kind IN ('app', 'theme')),
  slug        TEXT NOT NULL,
  name        TEXT NOT NULL,
  version     TEXT NOT NULL,
  summary     TEXT NOT NULL DEFAULT '',
  changelog   TEXT NOT NULL DEFAULT '',
  file_name   TEXT NOT NULL,
  file_path   TEXT NOT NULL,
  sha256      TEXT NOT NULL,
  size        INTEGER NOT NULL,
  status      TEXT NOT NULL DEFAULT 'pending'
                CHECK (status IN ('pending', 'approved', 'rejected')),
  uploader_id INTEGER REFERENCES users(id) ON DELETE SET NULL,
  created_at  INTEGER NOT NULL,
  reviewed_at INTEGER,
  reviewer_id INTEGER REFERENCES users(id) ON DELETE SET NULL,
  reason      TEXT NOT NULL DEFAULT '',
  downloads   INTEGER NOT NULL DEFAULT 0
);

CREATE UNIQUE INDEX IF NOT EXISTS items_unique
  ON items(kind, slug, version);
CREATE INDEX IF NOT EXISTS items_status ON items(status, kind, created_at);

CREATE TABLE IF NOT EXISTS attempts (
  id    INTEGER PRIMARY KEY AUTOINCREMENT,
  kind  TEXT NOT NULL,
  key   TEXT NOT NULL,
  ts    INTEGER NOT NULL
);
CREATE INDEX IF NOT EXISTS attempts_lookup ON attempts(kind, key, ts);

CREATE TABLE IF NOT EXISTS audit (
  id      INTEGER PRIMARY KEY AUTOINCREMENT,
  actor   INTEGER,
  action  TEXT NOT NULL,
  target  TEXT NOT NULL DEFAULT '',
  detail  TEXT NOT NULL DEFAULT '',
  ts      INTEGER NOT NULL
);
`;

function open() {
  if (db) return db;

  fs.mkdirSync(cfg.DATA_DIR, { recursive: true });
  fs.mkdirSync(cfg.UPLOAD_DIR, { recursive: true });

  db = new DatabaseSync(cfg.DB_PATH);
  db.exec(SCHEMA);
  return db;
}

function now() { return Date.now(); }

// -- users -----------------------------------------------------------------

function createUser(username, passHash, role = 'developer') {
  const st = open().prepare(
    'INSERT INTO users (username, pass_hash, role, created_at) VALUES (?, ?, ?, ?)'
  );
  const r = st.run(username, passHash, role, now());
  return Number(r.lastInsertRowid);
}

// Create the account and record the token as used in one transaction. This
// closes the check-then-insert race where two requests could both see the
// token as unused and each create an account with it.
//   -> { ok: true, userId } | { ok: false, reason: 'used'|'username' }
function createUserWithToken(username, passHash, token) {
  const d = open();
  d.exec('BEGIN IMMEDIATE');
  try {
    const seen = d.prepare('SELECT 1 FROM tokens WHERE token = ?').get(token);
    if (seen) {
      d.exec('ROLLBACK');
      return { ok: false, reason: 'used' };
    }
    const u = d.prepare(
      'INSERT INTO users (username, pass_hash, role, created_at) VALUES (?, ?, ?, ?)'
    ).run(username, passHash, 'developer', now());
    const userId = Number(u.lastInsertRowid);
    d.prepare(
      'INSERT INTO tokens (token, created_at, used_by, used_at) VALUES (?, ?, ?, ?)'
    ).run(token, now(), userId, now());
    d.exec('COMMIT');
    return { ok: true, userId };
  } catch (e) {
    try { d.exec('ROLLBACK'); } catch (_) { /* already rolled back */ }
    if (/UNIQUE constraint failed: users\.username/i.test(String(e && e.message))) {
      return { ok: false, reason: 'username' };
    }
    throw e;
  }
}

function userByName(username) {
  return open().prepare('SELECT * FROM users WHERE username = ?').get(username) || null;
}

function userById(id) {
  return open().prepare('SELECT * FROM users WHERE id = ?').get(id) || null;
}

function setPassword(id, passHash) {
  open().prepare('UPDATE users SET pass_hash = ? WHERE id = ?').run(passHash, id);
}

function setRole(id, role) {
  open().prepare('UPDATE users SET role = ? WHERE id = ?').run(role, id);
}

function listUsers() {
  return open().prepare(
    'SELECT u.*, (SELECT COUNT(*) FROM items i WHERE i.uploader_id = u.id) AS items'
    + ' FROM users u ORDER BY u.id'
  ).all();
}

// -- sessions --------------------------------------------------------------

function createSession(idHash, userId, csrf, expiresAt) {
  open().prepare(
    'INSERT INTO sessions (id, user_id, csrf, created_at, expires_at) VALUES (?, ?, ?, ?, ?)'
  ).run(idHash, userId, csrf, now(), expiresAt);
}

function sessionById(idHash) {
  return open().prepare(
    'SELECT s.*, u.username, u.role FROM sessions s JOIN users u ON u.id = s.user_id'
    + ' WHERE s.id = ? AND s.expires_at > ?'
  ).get(idHash, now()) || null;
}

function deleteSessionsForUser(userId) {
  open().prepare('DELETE FROM sessions WHERE user_id = ?').run(userId);
}

function deleteSession(idHash) {
  open().prepare('DELETE FROM sessions WHERE id = ?').run(idHash);
}

function pruneSessions() {
  open().prepare('DELETE FROM sessions WHERE expires_at <= ?').run(now());
}

// -- tokens ----------------------------------------------------------------

function createToken(token) {
  const r = open().prepare(
    'INSERT INTO tokens (token, created_at) VALUES (?, ?)'
  ).run(token, now());
  return Number(r.lastInsertRowid);
}

function tokenByValue(token) {
  return open().prepare('SELECT * FROM tokens WHERE token = ?').get(token) || null;
}

function tokenUse(id, userId) {
  open().prepare(
    'UPDATE tokens SET used_by = ?, used_at = ? WHERE id = ? AND used_by IS NULL'
  ).run(userId, now(), id);
}

function tokenFail(id) {
  open().prepare('UPDATE tokens SET fails = fails + 1 WHERE id = ?').run(id);
}

function listTokens() {
  return open().prepare(
    'SELECT t.*, u.username FROM tokens t LEFT JOIN users u ON u.id = t.used_by'
    + ' ORDER BY t.id DESC'
  ).all();
}

// -- items -----------------------------------------------------------------

function createItem(it) {
  const st = open().prepare(
    `INSERT INTO items
       (kind, slug, name, version, summary, changelog, file_name, file_path,
        sha256, size, status, uploader_id, created_at)
     VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, 'pending', ?, ?)`
  );
  const r = st.run(
    it.kind, it.slug, it.name, it.version, it.summary, it.changelog,
    it.file_name, it.file_path, it.sha256, it.size, it.uploader_id, now()
  );
  return Number(r.lastInsertRowid);
}

function itemById(id) {
  return open().prepare(
    'SELECT i.*, u.username AS uploader FROM items i'
    + ' LEFT JOIN users u ON u.id = i.uploader_id WHERE i.id = ?'
  ).get(id) || null;
}

function itemBySlug(kind, slug, version) {
  if (version == null) {
    return open().prepare(
      "SELECT * FROM items WHERE kind = ? AND slug = ? AND status = 'approved'"
      + ' ORDER BY created_at DESC LIMIT 1'
    ).get(kind, slug) || null;
  }
  return open().prepare(
    'SELECT * FROM items WHERE kind = ? AND slug = ? AND version = ?'
  ).get(kind, slug, version) || null;
}

function versionsOf(kind, slug) {
  return open().prepare(
    "SELECT * FROM items WHERE kind = ? AND slug = ? AND status = 'approved'"
    + ' ORDER BY created_at DESC'
  ).all(kind, slug);
}

function approvedLatest(kind) {
  // Newest approved row per slug.
  return open().prepare(
    `SELECT * FROM items i
      WHERE i.kind = ? AND i.status = 'approved'
        AND i.id = (SELECT j.id FROM items j
                     WHERE j.kind = i.kind AND j.slug = i.slug
                       AND j.status = 'approved'
                     ORDER BY j.created_at DESC LIMIT 1)
      ORDER BY i.name COLLATE NOCASE`
  ).all(kind);
}

function pendingItems() {
  return open().prepare(
    'SELECT i.*, u.username AS uploader FROM items i'
    + ' LEFT JOIN users u ON u.id = i.uploader_id'
    + " WHERE i.status = 'pending' ORDER BY i.created_at"
  ).all();
}

function itemsByUser(userId) {
  return open().prepare(
    'SELECT * FROM items WHERE uploader_id = ? ORDER BY created_at DESC'
  ).all(userId);
}

function setStatus(id, status, reviewerId, reason) {
  open().prepare(
    'UPDATE items SET status = ?, reviewer_id = ?, reviewed_at = ?, reason = ? WHERE id = ?'
  ).run(status, reviewerId, now(), reason || '', id);
}

function deleteItem(id) {
  open().prepare('DELETE FROM items WHERE id = ?').run(id);
}

function bumpDownload(kind, slug, version) {
  open().prepare(
    'UPDATE items SET downloads = downloads + 1 WHERE kind = ? AND slug = ? AND version = ?'
  ).run(kind, slug, version);
}

function stats() {
  const one = (sql) => open().prepare(sql).get();
  return {
    apps: one("SELECT COUNT(DISTINCT slug) AS n FROM items WHERE kind='app' AND status='approved'").n,
    themes: one("SELECT COUNT(DISTINCT slug) AS n FROM items WHERE kind='theme' AND status='approved'").n,
    pending: one("SELECT COUNT(*) AS n FROM items WHERE status='pending'").n,
    users: one('SELECT COUNT(*) AS n FROM users').n,
  };
}

// -- attempts (rate limiting) ---------------------------------------------

function hit(kind, key) {
  const t = now();
  open().prepare('INSERT INTO attempts (kind, key, ts) VALUES (?, ?, ?)')
    .run(kind, key, t);
}

function hits(kind, key, since) {
  const r = open().prepare(
    'SELECT COUNT(*) AS n FROM attempts WHERE kind = ? AND key = ? AND ts > ?'
  ).get(kind, key, since);
  return r.n;
}

function pruneAttempts(olderThan) {
  open().prepare('DELETE FROM attempts WHERE ts < ?').run(olderThan);
}

// -- audit -----------------------------------------------------------------

function audit(actor, action, target, detail) {
  open().prepare(
    'INSERT INTO audit (actor, action, target, detail, ts) VALUES (?, ?, ?, ?, ?)'
  ).run(actor, action, String(target || ''), String(detail || ''), now());
}

function recentAudit(limit = 50) {
  return open().prepare(
    'SELECT a.*, u.username FROM audit a LEFT JOIN users u ON u.id = a.actor'
    + ' ORDER BY a.id DESC LIMIT ?'
  ).all(limit);
}

module.exports = {
  open, now,
  createUser, createUserWithToken, userByName, userById, setRole, setPassword, listUsers,
  createSession, sessionById, deleteSession, deleteSessionsForUser, pruneSessions,
  createToken, tokenByValue, tokenUse, tokenFail, listTokens,
  createItem, itemById, itemBySlug, versionsOf, approvedLatest,
  pendingItems, itemsByUser, setStatus, deleteItem, bumpDownload, stats,
  hit, hits, pruneAttempts,
  audit, recentAudit,
};
