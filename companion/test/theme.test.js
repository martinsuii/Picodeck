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
