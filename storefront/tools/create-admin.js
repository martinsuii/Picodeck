#!/usr/bin/env node
'use strict';

// Create the first admin account, or change an existing user's role.
//
//   node tools/create-admin.js <username> [--password secret] [--role admin]
//
// With no --password the script prompts twice on the terminal.

const readline = require('node:readline');
const db = require('../lib/db');
const auth = require('../lib/auth');

function ask(question, hidden) {
  return new Promise((resolve) => {
    const rl = readline.createInterface({ input: process.stdin, output: process.stdout });
    if (!hidden) {
      rl.question(question, (a) => { rl.close(); resolve(a); });
      return;
    }
    process.stdout.write(question);
    const stdin = process.stdin;
    stdin.resume();
    let value = '';
    const onData = (ch) => {
      const s = ch.toString();
      for (const c of s) {
        if (c === '\n' || c === '\r') {
          stdin.removeListener('data', onData);
          process.stdout.write('\n');
          rl.close();
          resolve(value);
          return;
        }
        if (c === '\u007f' || c === '\b') value = value.slice(0, -1);
        else value += c;
      }
    };
    stdin.on('data', onData);
  });
}

async function main() {
  const args = process.argv.slice(2);
  const username = args.find((a) => !a.startsWith('--'));
  const passArg = args.indexOf('--password');
  const roleArg = args.indexOf('--role');
  const role = roleArg >= 0 ? args[roleArg + 1] : 'admin';

  if (!username) {
    console.error('usage: node tools/create-admin.js <username> [--password secret] [--role admin]');
    process.exit(2);
  }
  if (!['admin', 'reviewer', 'developer'].includes(role)) {
    console.error('role must be admin, reviewer or developer');
    process.exit(2);
  }

  db.open();
  const existing = db.userByName(username);

  if (existing) {
    db.setRole(existing.id, role);
    db.audit(null, 'cli-role', username, role);
    console.log(`${username}: role set to ${role}`);
    return;
  }

  let password = passArg >= 0 ? args[passArg + 1] : '';
  if (!password) {
    password = await ask('Password: ', true);
    const again = await ask('Repeat: ', true);
    if (password !== again) {
      console.error('passwords do not match');
      process.exit(1);
    }
  }
  if (password.length < 8) {
    console.error('password must be at least 8 characters');
    process.exit(1);
  }

  const hash = await auth.hashPassword(password);
  const id = db.createUser(username, hash, role);
  db.audit(null, 'cli-create', username, role);
  console.log(`created ${username} (${role}) with id ${id}`);
}

main().catch((err) => {
  console.error(err);
  process.exit(1);
});
