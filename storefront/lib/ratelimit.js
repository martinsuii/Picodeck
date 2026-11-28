'use strict';

// Per-identity rate limiting backed by SQLite so a restart does not hand a
// locked-out attacker a fresh budget.
//
//   hit(kind, key)   record an attempt, returns whether it is still allowed
//   blocked(kind, key)  check the current window without recording
//
// nginx also applies a coarse per-IP limit in front of this; these limits are
// the ones that understand usernames, tokens and accounts.

const db = require('./db');
const cfg = require('./config');

function windowOf(kind) {
  const spec = cfg.LIMITS[kind];
  if (!spec) throw new Error(`unknown rate limit: ${kind}`);
  return spec;
}

function blocked(kind, key) {
  const [max, win] = windowOf(kind);
  const used = db.hits(kind, key, Date.now() - win);
  return {
    blocked: used >= max,
    used,
    max,
    retryAfter: Math.ceil(win / 1000),
  };
}

function hit(kind, key) {
  const [max, win] = windowOf(kind);
  const used = db.hits(kind, key, Date.now() - win) + 1;
  db.hit(kind, key);
  return {
    blocked: used > max,
    used,
    max,
    retryAfter: Math.ceil(win / 1000),
  };
}

function prune() {
  // Keep one day longer than the widest window.
  const widest = Math.max(...Object.values(cfg.LIMITS).map((l) => l[1]));
  db.pruneAttempts(Date.now() - widest - 24 * 60 * 60 * 1000);
}

module.exports = { hit, blocked, prune };
