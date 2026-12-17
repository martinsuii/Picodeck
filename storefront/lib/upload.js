'use strict';

// Shared package submission path for the HTML upload form and the JSON API.
// Validates the package, stores the upload and creates a pending item.

const fs = require('fs');
const path = require('path');
const crypto = require('crypto');
const cfg = require('./config');
const db = require('./db');
const validate = require('./validate');

function submitPackage(user, input) {
  const kind = String(input.kind || '').trim();
  if (kind !== 'app' && kind !== 'theme') {
    return { ok: false, status: 400, error: 'Pick app or theme.' };
  }

  const file = input.file;
  if (!Buffer.isBuffer(file) || !file.length) {
    return { ok: false, status: 400, error: 'Choose a file to upload.' };
  }
  if (file.length > cfg.MAX_UPLOAD) {
    return { ok: false, status: 413, error: 'File is larger than 2 MB.' };
  }

  let meta;
  try {
    meta = kind === 'app' ? validate.parsePap(file) : validate.parseTheme(file);
  } catch (err) {
    return { ok: false, status: 400, error: err.message };
  }

  const slug = String(input.slug || '').trim().toLowerCase();
  if (!validate.validSlug(kind, slug)) {
    return {
      ok: false,
      status: 400,
      error: kind === 'app'
        ? 'App id: up to 8 chars, lowercase letters, digits, dash, underscore.'
        : 'Theme id: up to 12 chars, lowercase letters, digits, dash, underscore.',
    };
  }

  const version = String(input.version || meta.version || '1.0').trim();
  if (!validate.validVersion(version)) {
    return { ok: false, status: 400, error: 'Version: up to 16 chars, letters, digits, dot, dash.' };
  }

  const name = validate.oneLine(input.name || meta.name || slug, 40) || slug;

  if (db.itemBySlug(kind, slug, version)) {
    return { ok: false, status: 409, error: 'That version already exists. Bump the version number.' };
  }

  const sha = crypto.createHash('sha256').update(file).digest('hex');
  if (input.sha256 != null && String(input.sha256).trim() !== '') {
    if (String(input.sha256).trim().toLowerCase() !== sha) {
      return { ok: false, status: 400, error: 'SHA-256 does not match the uploaded file.' };
    }
  }

  const ext = kind === 'app' ? 'pap' : 'thm';
  const stored = path.join(cfg.UPLOAD_DIR, `${Date.now()}-${sha.slice(0, 12)}.${ext}`);
  fs.writeFileSync(stored, file);

  const id = db.createItem({
    kind,
    slug,
    name,
    version,
    summary: validate.cleanText(input.summary, 400) || validate.cleanText(meta.description || '', 400),
    changelog: validate.cleanText(input.changelog, 2000),
    file_name: `${slug}.${ext === 'pap' ? 'PAP' : 'Thm'}`,
    file_path: stored,
    sha256: sha,
    size: file.length,
    uploader_id: user.id,
  });

  db.audit(user.id, 'upload', `${kind}/${slug}@${version}`, `item ${id}`);
  return { ok: true, item: db.itemById(id) };
}

module.exports = { submitPackage };
