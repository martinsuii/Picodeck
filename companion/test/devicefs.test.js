'use strict';

const test = require('node:test');
const assert = require('node:assert');
const { EventEmitter } = require('node:events');
const devicefs = require('../lib/devicefs');

class FakeDevice extends EventEmitter {
  constructor() {
    super();
    this.sent = [];
  }

  sendQuiet(line) {
    this.send(line);
  }

  sendBatch(lines) {
    for (const line of lines) this.send(line);
  }

  send(line) {
    this.sent.push(line);
    if (line.startsWith('FS LS ')) {
      this.emit('line', 'FS');
      this.emit('line', 'F 1234 game.uf2');
      this.emit('line', 'D Arcade');
      this.emit('line', 'END');
    } else if (line.startsWith('FS PUT ')) {
      this.emit('line', 'READY');
    } else if (line === '.') {
      this.emit('line', 'OK 4');
    }
  }
}

test('devicefs lists files and directories', async () => {
  const dev = new FakeDevice();
  const r = await devicefs.list(dev, '/Arcade');
  assert.equal(r.path, 'Arcade');
  assert.deepEqual(r.entries, [
    { name: 'game.uf2', dir: false, size: 1234, mtime: 0 },
    { name: 'Arcade', dir: true, size: 0, mtime: 0 },
  ]);
  assert.equal(dev.sent[0], 'FS LS /Arcade');
});

test('devicefs uploads base64 chunks', async () => {
  const dev = new FakeDevice();
  const data = Buffer.alloc(200, 0x41);
  const progress = [];
  const r = await devicefs.put(dev, '/Apps/test.bin', data, (n, total) => progress.push([n, total]));
  assert.equal(r.size, 200);
  const put = dev.sent.find((l) => l.startsWith('FS PUT '));
  assert.ok(put.includes('200 /Apps/test.bin'));
  const chunks = dev.sent.filter((l) => l.startsWith('B '));
  assert.equal(chunks.length, 3);           // 88 + 88 + 24
  assert.ok(chunks.every((l) => l.length <= 160));
  assert.equal(progress[progress.length - 1][0], 200);
});

test('devicefs rejects a bad path', async () => {
  const dev = new FakeDevice();
  assert.throws(() => devicefs.put(dev, '../etc/passwd', Buffer.alloc(1)), /Invalid path/);
});
