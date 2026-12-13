'use strict';

// SD-card file service over the PicoPad companion link.
//
// The launcher implements the FS ... commands (see protocol.md). Transfers are
// line based and base64 encoded so they work unchanged over USB CDC, the WiFi
// module and the Android bridge.

const CHUNK = 88;              // base64 fits in one 160-byte protocol line
const BATCH = 16;              // lines between small flow-control pauses
const TIMEOUT = 20000;

function delay(ms) {
  return new Promise((resolve) => setTimeout(resolve, ms));
}

function cleanPath(p) {
  let s = String(p || '').replace(/\\/g, '/');
  if (!s.startsWith('/')) s = '/' + s;
  if (s.includes('..')) throw new Error('Invalid path');
  return s === '/' ? '/' : s.replace(/\/+$/g, '');
}

function encodeChunks(buffer) {
  const out = [];
  for (let i = 0; i < buffer.length; i += CHUNK) {
    out.push(buffer.subarray(i, i + CHUNK).toString('base64'));
  }
  return out;
}

class DeviceFs {
  constructor(device) {
    this.device = device;
    this.tail = Promise.resolve();
  }

  serial(fn) {
    const run = this.tail.then(fn, fn);
    this.tail = run.catch(() => {});
    return run;
  }

  waitFor(predicate, timeout = TIMEOUT) {
    return new Promise((resolve, reject) => {
      let timer = null;
      const onLine = (line) => {
        let ok;
        try {
          ok = predicate(line);
        } catch (e) {
          cleanup();
          reject(e);
          return;
        }
        if (!ok) return;
        cleanup();
        resolve(line);
      };
      const cleanup = () => {
        if (timer) clearTimeout(timer);
        this.device.removeListener('line', onLine);
      };
      timer = setTimeout(() => {
        cleanup();
        reject(new Error('PicoPad did not answer in time'));
      }, timeout);
      this.device.on('line', onLine);
    });
  }

  collectUntilEnd(onLine, timeout = TIMEOUT) {
    return new Promise((resolve, reject) => {
      let timer = null;
      const listener = (line) => {
        if (line.startsWith('> ')) return;
        if (line === 'END') {
          cleanup();
          resolve();
          return;
        }
        if (line.startsWith('ERR')) {
          cleanup();
          reject(new Error(line.slice(4).trim() || 'Device error'));
          return;
        }
        try {
          onLine(line);
        } catch (e) {
          cleanup();
          reject(e);
        }
      };
      const cleanup = () => {
        if (timer) clearTimeout(timer);
        this.device.removeListener('line', listener);
      };
      timer = setTimeout(() => {
        cleanup();
        reject(new Error('PicoPad did not answer in time'));
      }, timeout);
      this.device.on('line', listener);
    });
  }

  list(path) {
    const rel = cleanPath(path);
    return this.serial(async () => {
      const entries = [];
      const done = this.collectUntilEnd((line) => {
        if (line.startsWith('D ')) {
          entries.push({ name: line.slice(2), dir: true, size: 0, mtime: 0 });
        } else if (line.startsWith('F ')) {
          const rest = line.slice(2);
          const sp = rest.indexOf(' ');
          if (sp < 0) return;
          const size = Number(rest.slice(0, sp)) || 0;
          entries.push({ name: rest.slice(sp + 1), dir: false, size, mtime: 0 });
        }
      });
      (this.device.sendQuiet || this.device.send).call(this.device, `FS LS ${rel}`);
      await done;
      return { root: 'PicoPad', path: rel === '/' ? '' : rel.slice(1), entries };
    });
  }

  put(path, data, onProgress) {
    const rel = cleanPath(path);
    if (!rel || rel === '/') throw new Error('Invalid file path');
    const buf = Buffer.isBuffer(data) ? data : Buffer.from(data);
    const chunks = encodeChunks(buf);

    return this.serial(async () => {
      const ready = this.waitFor((l) => l === 'READY' || l.startsWith('ERR'));
      (this.device.sendQuiet || this.device.send).call(this.device, `FS PUT ${buf.length} ${rel}`);
      const r = await ready;
      if (r !== 'READY') throw new Error(r.slice(4).trim() || 'Upload rejected');

      let sent = 0;
      const quiet = (l) => (this.device.sendQuiet || this.device.send).call(this.device, l);
      const sendBatch = this.device.sendBatch
        ? (lines) => this.device.sendBatch(lines)
        : (lines) => lines.forEach(quiet);
      for (let i = 0; i < chunks.length; i += BATCH) {
        const lines = [];
        for (let j = 0; j < BATCH && i + j < chunks.length; j++) {
          lines.push(`B ${chunks[i + j]}`);
          sent += Math.min(CHUNK, buf.length - (i + j) * CHUNK);
        }
        sendBatch(lines);
        if (onProgress) onProgress(sent, buf.length);
        if (i + BATCH < chunks.length) await delay(4);
      }

      const done = this.waitFor((l) => l.startsWith('OK ') || l.startsWith('ERR'));
      (this.device.sendQuiet || this.device.send).call(this.device, '.');
      const end = await done;
      if (end.startsWith('ERR')) throw new Error(end.slice(4).trim() || 'Upload failed');
      const saved = end.split(' ').slice(2).join(' ').trim() || rel;
      return { path: saved, size: buf.length };
    });
  }
}

const cache = new WeakMap();

function fsFor(device) {
  let fs = cache.get(device);
  if (!fs) {
    fs = new DeviceFs(device);
    cache.set(device, fs);
  }
  return fs;
}

module.exports = {
  list: (device, path) => fsFor(device).list(path),
  put: (device, path, data, onProgress) => fsFor(device).put(path, data, onProgress),
};
