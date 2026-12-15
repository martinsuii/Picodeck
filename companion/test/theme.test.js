'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const theme = require('../lib/theme');

test('defaults expose the expected colours and elements', () => {
  const t = theme.defaults();
  assert.equal(t.bg, '000000');
  assert.equal(t.duck_color, 'FFFF00');
  assert.equal(t.duck.length, 4);
  assert.ok(Array.isArray(t.boot));
  assert.ok(Array.isArray(t.saver));
  // The defaults are returned fresh, not shared.
  t.bg = 'FFFFFF';
  assert.equal(theme.defaults().bg, '000000');
});

test('parseColor handles hex, named and variable colours', () => {
  assert.equal(theme.parseColor('#0f0', {}, '000000'), '00FF00');
  assert.equal(theme.parseColor('0x102030', {}, '000000'), '102030');
  assert.equal(theme.parseColor('red', {}, '000000'), 'FF0000');
  assert.equal(theme.parseColor('$accent', { accent: '123456' }, '000000'), '123456');
  assert.equal(theme.parseColor('bogus', {}, 'ABCDEF'), 'ABCDEF');
  assert.equal(theme.parseColor(null, {}, 'ABCDEF'), 'ABCDEF');
});

test('parse applies colours, variables and text fields', () => {
  const t = theme.parse([
    '# comment',
    'set accent = #ff8800',
    'name = Neon',
    'bg = $accent',
    'menu_bg = 101010',
    'home_title1 = Hello world',
    'home_time = 1',
    'menu_line_h = 9999',
  ].join('\n'));

  assert.equal(t.vars.accent, 'FF8800');
  assert.equal(t.bg, 'FF8800');
  assert.equal(t.menu_bg, '101010');
  assert.equal(t.home_title1, 'Hello world');
  assert.equal(t.home_time, 1);
  assert.equal(t.menu_line_h, 64); // clamped to 8..64
});

test('parse clamps and truncates values', () => {
  const t = theme.parse([
    'home_title1 = ' + 'x'.repeat(80),
    'home_title2 = ' + 'y'.repeat(80),
    'menu_help = ' + 'z'.repeat(100),
    'saver_timeout = 99999',
  ].join('\n'));
  assert.equal(t.home_title1.length, 31);
  assert.equal(t.home_title2.length, 31);
  assert.equal(t.menu_help.length, theme.TEXT_LEN);
  assert.equal(t.saver_timeout, 3600);
});

test('parse reads boot and saver elements', () => {
  const t = theme.parse([
    'boot = text,10,20,Hello,FFFF00,2,center',
    'boot = rect,0,0,320,240,101010',
    'saver = text,4,4,Screensaver,C0C0C0',
    'boot = nonsense,1,2,3',
  ].join('\n'));

  assert.equal(t.boot.length, 2);
  assert.equal(t.boot[0].type, 'text');
  assert.equal(t.boot[0].text, 'Hello');
  assert.equal(t.boot[0].color, 'FFFF00');
  assert.equal(t.boot[0].scale, 2);
  assert.equal(t.boot[0].align, 1);
  assert.equal(t.boot[1].type, 'rect');
  assert.equal(t.saver.length, 1);
  assert.equal(t.saver[0].type, 'text');
});

test('boot_append keeps the built-in elements in front', () => {
  const prepend = theme.parse('boot = text,1,1,Only,FFFFFF');
  const append = theme.parse('boot_append = 1\nboot = text,1,1,Only,FFFFFF');
  assert.equal(prepend.boot.length, 1);
  assert.ok(append.boot.length > 1);
  assert.equal(append.boot.at(-1).text, 'Only');
});

test('trailing comments are ignored but not on mascot art', () => {
  const t = theme.parse([
    'bg = 112233 ; background',
    'duck1 =  /\\ ; keep this',
  ].join('\n'));
  assert.equal(t.bg, '112233');
  assert.equal(t.duck[0], '/\\ ; keep this');
});

test('more than 16 colour variables produces a warning', () => {
  const lines = [];
  for (let i = 0; i < 17; i++) lines.push(`set c${i} = 00000${i % 10}`);
  const t = theme.parse(lines.join('\n'));
  assert.equal(Object.keys(t.vars).length, 16);
  assert.match(t.warnings.join('\n'), /More than 16 colour variables/);
});


test('rich metadata and schema version are parsed', () => {
  const t = theme.parse([
    'version=1',
    'name=Neon',
    'author=PicoDeck',
    'description=Cyberpunk palette',
    'tags=neon, dark, cyan',
    'min_launcher=1.0.8',
    'preview=Neon boot splash',
    'bg=000000',
  ].join('\n'));
  assert.equal(t.meta.schema, 1);
  assert.equal(t.meta.version, '1');
  assert.equal(t.meta.name, 'Neon');
  assert.equal(t.meta.author, 'PicoDeck');
  assert.equal(t.meta.description, 'Cyberpunk palette');
  assert.deepEqual(t.meta.tags, ['neon', 'dark', 'cyan']);
  assert.equal(t.meta.min_launcher, '1.0.8');
  assert.equal(t.meta.preview, 'Neon boot splash');
  assert.deepEqual(t.issues, []);
  assert.equal(theme.validate('version=1\nbg=000000\nmenu_bg=000000\n').ok, true);
});

test('validation reports line numbers for unknown keys, bad colours, bad elements and versions', () => {
  const v = theme.validate([
    'version=1',
    'bg=000000',
    'wat=1',
    'menu_text=notacolour',
    'boot=nonsense,1,2',
    'boot=text,1,2,Hi,ZZZZZZ',
  ].join('\n'));
  assert.equal(v.ok, false);
  assert.ok(v.issues.some((i) => i.line === 3 && i.code === 'unknown-key'));
  assert.ok(v.issues.some((i) => i.line === 4 && i.code === 'bad-color'));
  assert.ok(v.issues.some((i) => i.line === 5 && i.code === 'bad-element'));
  assert.ok(v.issues.some((i) => i.line === 6 && i.code === 'bad-color'));
  assert.match(v.warnings.join('\n'), /Line 3: unknown key "wat"/);

  const badVer = theme.validate('version=2\nbg=000000\n');
  assert.equal(badVer.ok, false);
  assert.ok(badVer.issues.some((i) => i.code === 'version' && /unsupported/.test(i.message)));
});

test('repository example themes carry rich metadata', () => {
  const fs = require('fs');
  const path = require('path');
  for (const name of ['neon.thm', 'showcase.thm']) {
    const text = fs.readFileSync(path.join(__dirname, '..', '..', 'themes', name), 'utf8');
    const v = theme.validate(text);
    assert.equal(v.ok, true, `${name}: ${v.warnings.join('; ')}`);
    assert.equal(v.meta.schema, 1);
    assert.ok(v.meta.name);
    assert.ok(v.meta.author);
    assert.ok(v.meta.description);
    assert.ok(v.meta.tags.length);
    assert.ok(v.meta.min_launcher);
    assert.ok(v.meta.preview);
  }
});
