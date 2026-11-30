// SPDX-License-Identifier: MIT
import { spawnSync } from 'node:child_process';
import { cp, mkdir, mkdtemp, rm, writeFile } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import path from 'node:path';
import assert from 'node:assert/strict';
import test from 'node:test';

test('discovers new command modules and forwards their arguments and exit code', async t => {
  const root = await mkdtemp(path.join(tmpdir(), 'deskonnect commands-'));
  t.after(() => rm(root, {recursive: true, force: true}));
  const cli = path.join(root, 'cli.mjs');
  await cp(new URL('../cli.mjs', import.meta.url), cli);
  await mkdir(path.join(root, 'commands'));
  await writeFile(path.join(root, 'commands/example.mjs'), `
    export const description = 'Example extension';
    export async function run(args) {
      console.log(JSON.stringify(args));
      return 7;
    }
  `);
  await writeFile(path.join(root, 'commands/notes.txt'), 'ignored');

  const execute = (...args) => spawnSync(process.execPath, [cli, ...args], {cwd: root, encoding: 'utf8'});
  const help = execute('--help');
  assert.equal(help.status, 0, help.stderr);
  assert.match(help.stdout, /example\s+Example extension/);
  assert.doesNotMatch(help.stdout, /notes/);
  const result = execute('example', '--message', 'with spaces');
  assert.equal(result.status, 7, result.stderr);
  assert.deepEqual(JSON.parse(result.stdout), ['--message', 'with spaces']);
  const unknown = execute('../cli');
  assert.equal(unknown.status, 1);
  assert.match(unknown.stderr, /Comando desconhecido/);
});
