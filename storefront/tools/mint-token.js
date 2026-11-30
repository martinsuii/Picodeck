#!/usr/bin/env node
'use strict';

// Mint a valid device token for testing (no PicoPad needed).
//   node tools/mint-token.js              # random nonce
//   node tools/mint-token.js 0123456789abcdef
//
// The token is accepted exactly once by /register, like a device-generated one.

const devtoken = require('../lib/token');

try {
  process.stdout.write(devtoken.mint(process.argv[2]) + '\n');
} catch (err) {
  console.error(err.message);
  process.exit(1);
}
