// SPDX-License-Identifier: MIT
// Exercise the published CLI in a fresh consuming project.
import { execFileSync, spawnSync } from 'node:child_process';
import { access, copyFile, mkdir, mkdtemp, readFile, readdir, rm, writeFile } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import path from 'node:path';
import assert from 'node:assert/strict';
import test from 'node:test';
import { setTimeout as delay } from 'node:timers/promises';

test('deskonnect install runs preflight and builds the shipped source in isolation', {
  skip: process.env.DESKONNECT_TEST_BUILD !== '1' && process.env.npm_lifecycle_event !== 'test:installer',
  timeout: 45 * 60_000
}, async t => {
  const root = await mkdtemp(path.join(tmpdir(), 'deskonnect npm e2e-'));
  t.after(() => rm(root, {recursive: true, force: true, maxRetries: 3}));
  const env = {...process.env, npm_config_cache: path.join(root, 'cache'), npm_config_audit: 'false',
               npm_config_fund: 'false'};
  let tarball = process.env.DESKONNECT_TEST_PACKAGE;
  if (tarball) tarball = path.resolve(tarball);
  else {
    execFileSync(process.execPath, [path.resolve(import.meta.dirname, '../pack.mjs')], {cwd: root, env});
    tarball = path.join(root, (await readdir(root)).find(f => f.endsWith('.tgz')));
  }
  // Use npm's CLI entry point on Windows to avoid shell interpolation of paths.
  const npmCli = process.env.npm_execpath;
  const npm = (args, cwd, environment) => {
    if (npmCli) return spawnSync(process.execPath, [npmCli, ...args], {env: environment, cwd, encoding: 'utf8', maxBuffer: 16 << 20});
    if (process.platform === 'win32') throw new Error('Defina npm_execpath como o caminho de npm-cli.js.');
    return spawnSync('npm', args, {env: environment, cwd, encoding: 'utf8', maxBuffer: 16 << 20});
  };

  const consumer = path.join(root, 'consumer with spaces');
  await mkdir(consumer);
  await writeFile(path.join(consumer, 'package.json'), '{"name":"consumer","private":true}');
  const installedCli = npm(['install', tarball], consumer, env);
  assert.equal(installedCli.status, 0, installedCli.stdout + installedCli.stderr);
  assert.doesNotMatch(installedCli.stdout + installedCli.stderr, /Verificando ferramentas e SDKs/);
  const destination = path.join(consumer, 'install destination');
  await mkdir(destination);
  const install = environment => npm(['exec', '--offline', '--', 'deskonnect', 'install',
    ...(process.platform === 'win32' ? ['--no-service'] : [])], destination, environment);
  if (process.platform === 'win32') {
    const prepared = npm(['exec', '--offline', '--', 'deskonnect', 'prepare-windows'], destination, env);
    assert.equal(prepared.status, 0, prepared.stdout + prepared.stderr);
  }
  const toolchain = path.join(root, 'missing.cmake');
  await writeFile(toolchain, 'set(CMAKE_DISABLE_FIND_PACKAGE_Qt6 TRUE)\nset(CMAKE_DISABLE_FIND_PACKAGE_OpenSSL TRUE)\n');
  const failed = install({...env, CMAKE_TOOLCHAIN_FILE: toolchain});
  assert.notEqual(failed.status, 0);
  assert.match(failed.stdout + failed.stderr, /ERRO +Deskonnect \/ Verificando ferramentas e SDKs/);
  assert.doesNotMatch(failed.stdout + failed.stderr, /Instalação concluída/);
  if (process.platform === 'win32') {
    assert.match(failed.stdout + failed.stderr, /Qt 6.7\+ para MSVC: componentes não encontrados: .*Network/);
    assert.match(failed.stdout + failed.stderr, /OpenSSL 3 de desenvolvimento não encontrado/);
  } else {
    assert.match(failed.stdout + failed.stderr, /Qt >= 6.7, componente Network/);
    assert.match(failed.stdout + failed.stderr, /OpenSSL >= 3/);
  }

  const result = install(env);
  assert.equal(result.status, 0, result.stdout + result.stderr);
  assert.match(result.stdout + result.stderr, /\[#####\] +Instalação concluída/);
  assert.match(result.stdout + result.stderr, /Augustos0204 e a NoctaCore/);
  const mac = process.platform === 'darwin';
  const bundle = path.join(destination, mac ? 'Deskonnect.app' : 'Deskonnect');
  const bin = path.join(bundle, mac ? 'Contents/MacOS' : process.platform === 'win32' ? '' : 'bin');
  const verify = () => npm(['exec', '--offline', '--', 'deskonnect', 'verify'], destination, env);
  const verified = verify();
  assert.equal(verified.status, 0, verified.stdout + verified.stderr);
  assert.match(verified.stdout, /Instalação local verificada/);
  const launcher = path.join(bin, mac ? 'Deskonnect' : process.platform === 'win32' ? 'deskonnect.exe' : 'deskonnect');
  for (const [flag, expected] of [['-h', /Usage:/], ['--help', /Usage:/], ['-v', /Deskonnect/], ['--version', /Deskonnect/]]) {
    const run = spawnSync(launcher, [flag], {encoding: 'utf8', timeout: 10000});
    assert.equal(run.status, 0, run.stderr);
    assert.match(run.stdout, expected);
  }
  assert.equal(spawnSync(launcher, ['--unknown'], {timeout: 10000}).status, 3);
  if (process.platform === 'win32') {
    // Exercise the default Explorer entry without leaving a real tray running on the test machine.
    const tray = path.join(bin, 'deskonnect-desktop.exe');
    const marker = path.join(root, 'tray-started');
    const stub = path.join(root, 'tray-stub.cjs');
    await writeFile(stub, "require('node:fs').writeFileSync(process.env.TRAY_MARKER, process.execPath); process.exit(0);");
    await copyFile(process.execPath, tray);
    execFileSync(path.join(bin, 'deskonnect.exe'), [], {cwd: destination, timeout: 10000, stdio: 'ignore',
      env: {...env, TRAY_MARKER: marker, NODE_OPTIONS: '--require "' + stub + '"'}});
    const deadline = Date.now() + 10000;
    while (!(await access(marker).then(() => true, () => false)) && Date.now() < deadline) await delay(50);
    assert.equal((await readFile(marker, 'utf8')).toLowerCase(), tray.toLowerCase());
  }
  // Damage only the disposable installation and require an actionable failure.
  await rm(path.join(bin, 'deskonnect-desktop' + (process.platform === 'win32' ? '.exe' : '')));
  const incomplete = verify();
  assert.equal(incomplete.status, 1);
  assert.match(incomplete.stderr, /deskonnect-desktop/);
});
