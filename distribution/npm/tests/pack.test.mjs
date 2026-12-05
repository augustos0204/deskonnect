// SPDX-License-Identifier: MIT
import { execFileSync } from 'node:child_process';
import { mkdir, mkdtemp, readFile, readdir, rm, writeFile } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import path from 'node:path';
import assert from 'node:assert/strict';
import test from 'node:test';

test('public npm tarball contains build sources without local build products', async t => {
  const dir = await mkdtemp(path.join(tmpdir(), 'deskonnect npm pack-'));
  t.after(() => rm(dir, {recursive: true, force: true}));
  execFileSync(process.execPath, [path.resolve(import.meta.dirname, '../pack.mjs')], {
    cwd: dir, env: {...process.env, npm_config_cache: path.join(dir, 'cache')}, stdio: 'pipe'
  });
  const [tgz] = (await readdir(dir)).filter(n => n.endsWith('.tgz'));
  execFileSync('tar', ['-xf', tgz], {cwd: dir});
  const pkg = JSON.parse(await readFile(path.join(dir, 'package/package.json')));
  assert.equal(pkg.name, '@noctacore/deskonnect');
  assert.equal(pkg.scripts?.postinstall, undefined);
  const dev = JSON.parse(await readFile(new URL('../../../cli/package.json', import.meta.url)));
  assert.equal(pkg.dependencies['terminal-kit'], dev.dependencies['terminal-kit']);
  assert.equal(pkg.bin.deskonnect, 'cli/cli.mjs');
  assert.match(await readFile(path.join(dir, 'package/cli/cli.mjs'), 'utf8'), /^#!\/usr\/bin\/env node/);
  const installerFiles = await readdir(path.join(dir, 'package/cli/install'));
  for (const file of ['windows-service.ps1', 'stop-local.mjs', 'stop-local-mac.js'])
    assert.ok(installerFiles.includes(file));
  assert.ok(!installerFiles.includes('daemon.wxs'));
  const files = execFileSync('tar', ['-tf', 'package/cli/source.tar.gz'], {cwd: dir, encoding: 'utf8'}).split('\n');
  for (const entry of ['CMakePresets.json', 'src/apps/res/Deskonnect.icns', 'tauri-ui/src-tauri/Cargo.lock'])
    assert.ok(files.includes(entry));
  assert.ok(!files.some(f => /(^|\/)(\.git|target|build|node_modules)(\/|$)/.test(f)));

  const env = {...process.env, npm_config_audit: 'false', npm_config_fund: 'false'};
  const npm = (args, cwd) => {
    const options = {cwd, env, encoding: 'utf8'};
    return process.platform === 'win32'
      ? execFileSync('cmd.exe', ['/d', '/c', 'npm', ...args], options)
      : execFileSync('npm', args, options);
  };
  await writeFile(path.join(dir, 'package.json'), '{"name":"test-consumer","private":true}');
  const output = npm(['install', './' + tgz], dir);
  assert.doesNotMatch(output, /Verificando ferramentas e SDKs/);
  assert.ok(!(await readdir(dir)).some(entry => ['Deskonnect.app', 'Deskonnect'].includes(entry)));
  const destination = path.join(dir, 'destination with spaces');
  await mkdir(destination);
  const help = npm(['exec', '--offline', '--', 'deskonnect', '--help'], destination);
  assert.match(help, /install\s+Compila/);
  assert.match(help, /uninstall\s+Remove/);
  assert.match(help, /prepare-windows\s+Prepara/);
});
