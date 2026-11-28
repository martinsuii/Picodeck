#!/usr/bin/env node
'use strict';

// Import an already-approved package straight into the published tree.
// Useful for seeding the store with the packages that shipped before the
// upload flow existed.
//
//   node tools/import.js <app|theme> <file> <slug> <version> [name] [summary]

const fs = require('node:fs');
const path = require('node:path');
const crypto = require('node:crypto');

const db = require('../lib/db');
const cfg = require('../lib/config');
const validate = require('../lib/validate');
const publish = require('../lib/publish');

function usage() {
  console.error('usage: node tools/import.js <app|theme> <file> <slug> <version> [name] [summary]');
  process.exit(2);
}

function main() {
  const [kind, file, slug, version, name, summary] = process.argv.slice(2);
  if (!kind || !file || !slug || !version) usage();
  if (kind !== 'app' && kind !== 'theme') usage();
  if (!validate.validSlug(kind, slug)) {
    console.error(`bad slug "${slug}"`);
    process.exit(1);
  }
  if (!validate.validVersion(version)) {
    console.error(`bad version "${version}"`);
    process.exit(1);
  }
  if (!fs.existsSync(file)) {
    console.error(`no such file: ${file}`);
    process.exit(1);
  }

  db.open();

  const data = fs.readFileSync(file);
  const meta = kind === 'app' ? validate.parsePap(data) : validate.parseTheme(data);
  const sha = crypto.createHash('sha256').update(data).digest('hex');
  const ext = kind === 'app' ? 'pap' : 'thm';

  const existing = db.itemBySlug(kind, slug, version);
  if (existing) {
    db.setStatus(existing.id, 'approved', null, '');
    console.log(`${kind}/${slug}@${version} already imported; marked approved.`);
  } else {
    fs.mkdirSync(cfg.UPLOAD_DIR, { recursive: true });
    const stored = path.join(cfg.UPLOAD_DIR, `import-${sha.slice(0, 12)}.${ext}`);
    fs.copyFileSync(file, stored);

    const id = db.createItem({
      kind,
      slug,
      name: validate.oneLine(name || meta.name || slug, 40) || slug,
      version,
      summary: validate.cleanText(summary || '', 400),
      changelog: '',
      file_name: `${slug}.${ext === 'pap' ? 'PAP' : 'Thm'}`,
      file_path: stored,
      sha256: sha,
      size: data.length,
      uploader_id: null,
    });
    db.setStatus(id, 'approved', null, '');
    console.log(`imported ${kind}/${slug}@${version} as item ${id} (${data.length} bytes)`);
  }

  const report = publish.publishAll();
  if (report.errors.length) {
    console.error('publish errors:', report.errors);
    process.exit(1);
  }
  console.log(`published: ${report.apps} app packages, ${report.themes} theme packages`);
}

main();
