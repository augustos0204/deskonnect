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

test('service-only uninstall skips the local installation', async t => {
  const root = await mkdtemp(path.join(tmpdir(), 'deskonnect-service-command-'));
  t.after(() => rm(root, {recursive: true, force: true}));
  await cp(new URL('../commands', import.meta.url), path.join(root, 'commands'), {recursive: true});
  await mkdir(path.join(root, 'install'));
  await writeFile(path.join(root, 'install/install.mjs'), `
    export function removeInstallation(destination, removeService) {
      if (destination !== process.cwd() || removeService) throw new Error('unexpected installation or service removal');
      return 'local build removed';
    }
    export function uninstallWindowsService() { return 'service removed'; }
  `);
  await cp(new URL('../install/setup-ui.mjs', import.meta.url), path.join(root, 'install/setup-ui.mjs'));
  await writeFile(path.join(root, 'test.mjs'), `
    import assert from 'node:assert/strict';
    import {run as uninstall} from './commands/uninstall.mjs';
    Object.defineProperty(process, 'platform', {value: 'win32'});
    assert.equal(await uninstall(['--service']), 0);
    assert.equal(await uninstall([]), 0);
    assert.equal(await uninstall(['--no-service']), 0);
    await assert.rejects(uninstall(['--service', '--no-service']), /Uso/);
  `);
  const result = spawnSync(process.execPath, ['test.mjs'], {cwd: root, encoding: 'utf8'});
  assert.equal(result.status, 0, result.stderr);
  assert.equal(result.stderr.match(/service removed/g)?.length, 1);
  assert.equal(result.stderr.match(/local build removed/g)?.length, 2);
});
