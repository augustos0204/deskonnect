// SPDX-License-Identifier: MIT
// This integration test runs the npm lifecycle in a fresh consuming project.
import { execFileSync, spawnSync } from 'node:child_process';
import { access, mkdir, mkdtemp, readdir, rm, writeFile } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import path from 'node:path';
import assert from 'node:assert/strict';
import test from 'node:test';

test('npm install runs preflight and builds the shipped source in isolation', {
  skip: process.env.DESKONNECT_TEST_BUILD !== '1',
  timeout: 45 * 60_000
}, async t => {
  const root = await mkdtemp(path.join(tmpdir(), 'deskonnect npm e2e-'));
  t.after(() => rm(root, {recursive: true, force: true}));
  const env = {...process.env, npm_config_cache: path.join(root, 'cache'), npm_config_audit: 'false',
               npm_config_fund: 'false'};
  let tarball = process.env.DESKONNECT_TEST_PACKAGE;
  if (!tarball) {
    execFileSync(process.execPath, [path.resolve(import.meta.dirname, '../pack.mjs')], {cwd: root, env});
    tarball = path.join(root, (await readdir(root)).find(f => f.endsWith('.tgz')));
  }
  // Use npm's CLI entry point on Windows to avoid shell interpolation of paths.
  const npmCli = process.env.npm_execpath;
  const install = (cwd, environment) => {
    const args = ['install', '--foreground-scripts', tarball];
    if (npmCli) return spawnSync(process.execPath, [npmCli, ...args], {env: environment, cwd, encoding: 'utf8', maxBuffer: 16 << 20});
    if (process.platform === 'win32') throw new Error('Defina npm_execpath como o caminho de npm-cli.js.');
    return spawnSync('npm', args, {env: environment, cwd, encoding: 'utf8', maxBuffer: 16 << 20});
  };

  const consumer = path.join(root, 'consumer with spaces');
  await mkdir(consumer);
  await writeFile(path.join(consumer, 'package.json'), '{"name":"consumer","private":true}');
  const toolchain = path.join(root, 'missing.cmake');
  await writeFile(toolchain, 'set(CMAKE_DISABLE_FIND_PACKAGE_Qt6 TRUE)\nset(CMAKE_DISABLE_FIND_PACKAGE_OpenSSL TRUE)\n');
  const failed = install(consumer, {...env, CMAKE_TOOLCHAIN_FILE: toolchain});
  assert.notEqual(failed.status, 0);
  assert.match(failed.stdout + failed.stderr, /ERRO +Deskonnect \/ Verificando ferramentas e SDKs/);
  assert.doesNotMatch(failed.stdout + failed.stderr, /Instalação concluída/);
  assert.match(failed.stdout + failed.stderr, /Qt >= 6.7, componente Widgets/);
  assert.match(failed.stdout + failed.stderr, /OpenSSL >= 3/);

  const result = install(consumer, env);
  assert.equal(result.status, 0, result.stdout + result.stderr);
  assert.match(result.stdout + result.stderr, /\[#####\] +Instalação concluída/);
  assert.match(result.stdout + result.stderr, /Augustos0204 e a NoctaCore/);
  const mac = process.platform === 'darwin';
  const bundle = path.join(consumer, mac ? 'Deskonnect.app' : 'Deskonnect');
  const bin = path.join(bundle, mac ? 'Contents/MacOS' : process.platform === 'win32' ? '' : 'bin');
  await access(path.join(bin, 'deskonnect-desktop' + (process.platform === 'win32' ? '.exe' : '')));
  if (mac) execFileSync('codesign', ['--verify', '--deep', '--strict', bundle]);
});
