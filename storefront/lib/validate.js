'use strict';

// Upload validation. Both formats are simple enough to check without running
// anything: a .pap is a header plus a table of contents, a .thm is text.
//
// Nothing here executes the package. The point is to reject malformed files
// early and to pull out the metadata a moderator needs before approving.

const PAP_MAGIC = 'PAPP';
const PAP_VERSION = 1;
const TOC_SIZE = 40;

const APP_SLUG = /^[a-z0-9][a-z0-9_-]{0,7}$/;
const THEME_SLUG = /^[a-z0-9][a-z0-9_-]{0,10}$/;
const VERSION = /^[0-9A-Za-z._-]{1,16}$/;
const USERNAME = /^[a-z0-9][a-z0-9_.-]{2,23}$/i;

function cleanText(s, max) {
  return String(s == null ? '' : s)
    .replace(/[\u0000-\u0008\u000b-\u001f\u007f]/g, '')
    .replace(/\r\n?/g, '\n')
    .trim()
    .slice(0, max);
}

function oneLine(s, max) {
  return cleanText(s, max).replace(/[|\n]/g, ' ').replace(/\s+/g, ' ').trim();
}

// -- .pap ------------------------------------------------------------------

function parsePap(buf) {
  if (buf.length < 12 + TOC_SIZE) throw new Error('File is too small to be a .pap package.');
  if (buf.toString('latin1', 0, 4) !== PAP_MAGIC) throw new Error('Not a .pap package (missing PAPP header).');

  const version = buf.readUInt16LE(4);
  const count = buf.readUInt16LE(6);
  if (version !== PAP_VERSION) throw new Error(`Unsupported .pap version ${version}.`);
  if (count < 1 || count > 64) throw new Error('Package has an implausible file count.');

  const tocEnd = 12 + TOC_SIZE * count;
  if (tocEnd > buf.length) throw new Error('Package table of contents is truncated.');

  const files = [];
  for (let i = 0; i < count; i++) {
    const off = 12 + TOC_SIZE * i;
    let name = buf.toString('latin1', off, off + 32).replace(/\0.*$/, '');
    if (!name) throw new Error('Package contains an unnamed entry.');
    if (!/^[A-Z0-9._-]{1,31}$/i.test(name)) throw new Error(`Bad entry name "${name}".`);
    // ".." and "." pass the character check but are never valid entries.
    if (name === '.' || name === '..') throw new Error(`Bad entry name "${name}".`);
    const start = buf.readUInt32LE(off + 32);
    const size = buf.readUInt32LE(off + 36);
    if (start + size > buf.length) throw new Error(`Entry "${name}" runs past the end of the file.`);
    files.push({ name: name.toUpperCase(), start, size });
  }

  const byName = new Map(files.map((f) => [f.name, f]));
  if (!byName.has('APP.BIN')) throw new Error('Package has no APP.BIN.');
  if (!byName.has('APP.INI')) throw new Error('Package has no APP.INI.');

  const ini = byName.get('APP.INI');
  const text = buf.toString('latin1', ini.start, ini.start + ini.size);
  const iniFields = {};
  for (const line of text.split(/\r?\n/)) {
    const eq = line.indexOf('=');
    if (eq <= 0) continue;
    iniFields[line.slice(0, eq).trim().toLowerCase()] = line.slice(eq + 1).trim();
  }

  const bin = byName.get('APP.BIN');
  if (bin.size < 64) throw new Error('APP.BIN looks empty.');

  return {
    kind: 'app',
    name: oneLine(iniFields.name || '', 40),
    version: oneLine(iniFields.version || '', 16),
    author: oneLine(iniFields.author || '', 40),
    files: files.map((f) => ({ name: f.name, size: f.size })),
  };
}

// -- .thm ------------------------------------------------------------------

function parseTheme(buf) {
  if (buf.length === 0) throw new Error('Theme file is empty.');
  if (buf.length > 64 * 1024) throw new Error('Theme file is too large (64 KB max).');

  const text = buf.toString('utf8');
  if (text.includes('\uFFFD')) throw new Error('Theme file is not valid UTF-8.');
  for (const ch of text) {
    const c = ch.codePointAt(0);
    if (c === 9 || c === 10 || c === 13) continue;
    if (c < 0x20 || c === 0x7f) throw new Error('Theme file contains control characters.');
  }

  let keys = 0;
  const meta = {
    name: '', author: '', description: '', version: '', tags: [], min_launcher: '', preview: '',
  };
  for (const raw of text.split(/\r?\n/)) {
    const line = raw.trim();
    if (!line || line.startsWith('#') || line.startsWith(';')) continue;
    const eq = line.indexOf('=');
    if (eq <= 0) continue;
    const key = line.slice(0, eq).trim().toLowerCase();
    let value = line.slice(eq + 1).trim();
    if (!key.startsWith('duck')) {
      const m = value.match(/^(.*?)(?:\s;.*)$/);
      if (m) value = m[1].trim();
    }
    if (/^[a-z][a-z0-9_]*$/.test(key)) keys++;
    if (key === 'version') {
      const m = value.match(/^v?(\d+)/i);
      if (!m || Number(m[1]) !== 1) throw new Error(`Unsupported theme version "${value}".`);
      meta.version = oneLine(value, 16);
    } else if (key === 'name') meta.name = oneLine(value, 40);
    else if (key === 'author') meta.author = oneLine(value, 40);
    else if (key === 'description') meta.description = cleanText(value, 400);
    else if (key === 'tags') {
      meta.tags = value.split(',').map((x) => oneLine(x, 24)).filter(Boolean).slice(0, 12);
    } else if (key === 'min_launcher') meta.min_launcher = oneLine(value, 16);
    else if (key === 'preview') meta.preview = oneLine(value, 120);
  }

  if (keys < 2) throw new Error('This does not look like a theme (no key=value settings found).');

  return {
    kind: 'theme',
    name: meta.name,
    version: meta.version,
    author: meta.author,
    description: meta.description,
    tags: meta.tags,
    min_launcher: meta.min_launcher,
    preview: meta.preview,
    files: [],
  };
}

// -- helpers ---------------------------------------------------------------

function validSlug(kind, slug) {
  return (kind === 'app' ? APP_SLUG : THEME_SLUG).test(String(slug || ''));
}

function validVersion(v) {
  return VERSION.test(String(v || ''));
}

function validUsername(u) {
  return USERNAME.test(String(u || ''));
}

function validToken(t) {
  // 32 hex digits: 16-digit nonce + 16-digit HMAC (see lib/token.js).
  return /^[0-9A-F]{32}$/.test(normalizeToken(t));
}

function normalizeToken(t) {
  return String(t || '').trim().replace(/^PICO-DEV-/i, '').replace(/-/g, '').toUpperCase();
}

module.exports = {
  parsePap, parseTheme, validSlug, validVersion, validUsername, validToken,
  normalizeToken, cleanText, oneLine,
};
