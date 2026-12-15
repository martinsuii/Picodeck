'use strict';

// Decode the compact crash payloads embedded in PicoDeck BSOD QR codes.
// Payloads are base64url (no padding) little-endian binary. The /crash route
// serves the resulting report as text/plain, so it works without any storage
// or account and no SD card is needed on the PicoPad.

function decodeBase64Url(text) {
  const s = String(text || '');
  if (!s || s.length > 400 || !/^[A-Za-z0-9_-]+$/.test(s)) return null;
  const pad = (4 - (s.length % 4)) % 4;
  if (pad === 3) return null;
  const buf = Buffer.from(s.replace(/-/g, '+').replace(/_/g, '/') + '='.repeat(pad), 'base64');
  // Canonical base64url check.
  const again = buf.toString('base64').replace(/\+/g, '-').replace(/\//g, '_').replace(/=+$/, '');
  if (again !== s) return null;
  return buf;
}

function hex(v, width = 8) {
  return '0x' + (v >>> 0).toString(16).toUpperCase().padStart(width, '0');
}

function readRegs(buf, off) {
  if (buf.length < off + 44) return null;
  const names = ['PC', 'CFSR', 'HFSR', 'R0', 'R1', 'R2', 'R3', 'R12', 'LR', 'xPSR', 'SP'];
  const out = [];
  for (let i = 0; i < names.length; i++) {
    out.push(`${names[i]}: ${hex(buf.readUInt32LE(off + i * 4))}`);
  }
  return out;
}

function cleanId(buf, off) {
  return buf.slice(off, off + 8).toString('utf8').replace(/\0.*$/, '').trim() || '?';
}

function decodeCrash(payload) {
  const buf = decodeBase64Url(payload);
  if (!buf || !buf.length) return { ok: false, error: 'Invalid crash payload' };
  const type = String.fromCharCode(buf[0]);

  if (type === 'L') {
    if (buf.length < 50) return { ok: false, error: 'Truncated launcher crash payload' };
    const version = `${buf[1]}.${buf[2]}.${buf[3]}`;
    const irq = buf.readUInt16LE(4);
    const regs = readRegs(buf, 6);
    if (!regs) return { ok: false, error: 'Truncated launcher crash payload' };
    const lines = [
      'PicoDeck launcher crash',
      `Version: ${version}`,
      `IRQ: ${hex(irq, 2)}`,
      ...regs,
    ];
    return { ok: true, type: 'launcher', text: lines.join('\n') + '\n' };
  }

  if (type === 'F') {
    if (buf.length < 55) return { ok: false, error: 'Truncated app crash payload' };
    const id = cleanId(buf, 1);
    const irq = buf.readUInt16LE(9);
    const regs = readRegs(buf, 11);
    if (!regs) return { ok: false, error: 'Truncated app crash payload' };
    const lines = [
      'PicoDeck app crash',
      `App: ${id}`,
      `IRQ: ${hex(irq, 2)}`,
      ...regs,
    ];
    return { ok: true, type: 'app-fault', text: lines.join('\n') + '\n' };
  }

  if (type === 'A') {
    if (buf.length < 13) return { ok: false, error: 'Truncated app crash payload' };
    const id = cleanId(buf, 1);
    const code = buf.readUInt32LE(9);
    const rest = buf.slice(13).toString('utf8').split('\x1f').map((s) => s.trim()).filter(Boolean);
    const lines = [
      'PicoDeck app crash',
      `App: ${id}`,
      `Code: ${hex(code)}`,
      ...rest,
    ];
    return { ok: true, type: 'app', text: lines.join('\n') + '\n' };
  }

  if (type === 'W') {
    if (buf.length < 3) return { ok: false, error: 'Truncated WiFi crash payload' };
    const stage = buf.readUInt16LE(1);
    return {
      ok: true,
      type: 'wifi',
      text: `PicoDeck WiFi module crash\nStage: ${hex(stage, 2)}\n`,
    };
  }

  return { ok: false, error: 'Unknown crash payload type' };
}

module.exports = { decodeCrash, decodeBase64Url };
