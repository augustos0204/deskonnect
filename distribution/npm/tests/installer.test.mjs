// SPDX-License-Identifier: MIT
import test from 'node:test';
import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { execFileSync } from 'node:child_process';
import { mkdtemp, mkdir, readFile, readdir, rm, writeFile } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { atLeast, deliver, download, installTools, manifestFor, rustTools, setupLogger, systemRequirements } from '../install.mjs';

async function sandbox(t) {
  const dir = await mkdtemp(path.join(tmpdir(), 'deskonnect test-'));
  t.after(() => rm(dir, {recursive: true, force: true}));
  return dir;
}

test('each OS and architecture has pinned native tools', async () => {
  for (const os of ['linux', 'darwin', 'win32']) {
    for (const arch of ['x64', 'arm64']) {
      const {host, cmake, ninja, rust} = await manifestFor(os, arch);
      assert.ok(host.startsWith(arch === 'x64' ? 'x86_64' : 'aarch64'));
      assert.equal(rust.length, 3);
      for (const asset of [cmake, ninja, ...rust]) {
        assert.equal(new URL(asset.url).protocol, 'https:');
        assert.match(asset.sha256, /^[a-f0-9]{64}$/);
      }
      for (const asset of rust) assert.ok(asset.url.includes(host));
    }
  }
  await assert.rejects(manifestFor('linux', 'ia32'), /sem manifesto/);
});

test('compares tool versions numerically, including absent or old tools', () => {
  assert.ok(atLeast('cmake version 3.31.12', '3.24'));
  assert.ok(atLeast('rustc 1.90.0 (abc)', '1.90'));
  for (const input of [null, '3.9', 'unknown']) assert.equal(atLeast(input, '3.24'), false);
});

test('reports missing native requirements together, scoped to the OS', () => {
  const missing = systemRequirements('linux', {}, (cmd, args) => {
    if (cmd === 'cc' || (cmd === 'pkg-config' && args[0] === '--exists')) return null;
    return 'ok';
  });
  assert.ok(missing.some(x => x.includes('Compilador C:')));
  assert.ok(missing.some(x => x.includes('libportal')));
  assert.ok(missing.some(x => x.includes('webkit')));
  assert.ok(!missing.some(x => x.includes('Windows')));
  assert.equal(systemRequirements('darwin', {}, () => null).length, 3);
  assert.equal(systemRequirements('win32', {}, () => null).length, 3);
});

test('validates downloaded bytes before they may be extracted', async t => {
  const dir = await sandbox(t);
  const bytes = Buffer.from('portable');
  const asset = {url: 'https://example.org/tool', sha256: createHash('sha256').update(bytes).digest('hex')};
  const progress = [];
  await download(asset, path.join(dir, 'good'),
    () => new Response(bytes, {headers: {'Content-Length': String(bytes.length)}}),
    (received, total) => progress.push([received, total]));
  assert.deepEqual(progress.at(-1), [bytes.length, bytes.length]);
  assert.deepEqual(await readFile(path.join(dir, 'good')), bytes);
  await assert.rejects(download(asset, path.join(dir, 'bad'), () => new Response('wrong')), /SHA-256/);
  await assert.rejects(download(asset, path.join(dir, '404'), () => new Response('', {status: 404})), /404/);
  await assert.rejects(download({...asset, url: 'http://example.org'}, path.join(dir, 'http')), /URL/);
});

test('only downloads missing or incompatible tools and reuses the result', {skip: process.platform === 'win32'}, async t => {
  const dir = await sandbox(t);
  const local = path.join(dir, "local");
  await mkdir(local);
  const env = {PATH: local};
  await writeFile(path.join(local, 'cmake'), '#!/bin/sh\necho 3.9.0', {mode: 0o755});
  await writeFile(path.join(local, 'ninja'), '#!/bin/sh\necho 1.13', {mode: 0o755});
  const manifest = await manifestFor(process.platform, process.arch);
  const calls = [];
  async function extract(asset, dest) {
    calls.push(asset);
    const bin = path.join(dest, asset.bin);
    await mkdir(bin, {recursive: true});
    await writeFile(path.join(bin, 'cmake'), '#!/bin/sh\necho 3.31', {mode: 0o755});
  }
  await installTools(manifest, dir, env, extract);
  await installTools(manifest, dir, env, extract);
  assert.deepEqual(calls, [manifest.cmake]);
});

test('delivery updates owned installations and preserves unrelated or failed destinations', async t => {
  const dir = await sandbox(t);
  const app = path.join(dir, 'app');
  const dest = path.join(dir, 'output');
  await mkdir(app); await mkdir(dest);
  await writeFile(path.join(app, 'executable'), 'v1');
  const read = () => readFile(path.join(dest, 'Deskonnect', 'executable'), 'utf8');
  await mkdir(path.join(dest, 'Deskonnect'));
  await assert.rejects(deliver(app, dest, 'Deskonnect'), /sem registro/);
  await rm(path.join(dest, 'Deskonnect'), {recursive: true});
  await deliver(app, dest, 'Deskonnect');
  await assert.rejects(deliver(path.join(dir, 'missing'), dest, 'Deskonnect'));
  assert.equal(await read(), 'v1');
  await writeFile(path.join(app, 'executable'), 'v2');
  await deliver(app, dest, 'Deskonnect');
  assert.equal(await read(), 'v2');
  assert.ok(!(await readdir(dest)).includes('.deskonnect-install.lock'));
});

test('public npm tarball contains build sources without local build products', async t => {
  const dir = await sandbox(t);
  execFileSync(process.execPath, [path.resolve(import.meta.dirname, '../pack.mjs')], {
    cwd: dir, env: {...process.env, npm_config_cache: path.join(dir, 'cache')}, stdio: 'pipe'
  });
  const [tgz] = (await readdir(dir)).filter(n => n.endsWith('.tgz'));
  execFileSync('tar', ['-xf', tgz], {cwd: dir});
  const pkg = JSON.parse(await readFile(path.join(dir, 'package/package.json')));
  assert.equal(pkg.name, '@noctacore/deskonnect');
  assert.equal(pkg.scripts.postinstall, 'node install.mjs');
  const files = execFileSync('tar', ['-tf', 'package/source.tar.gz'], {cwd: dir, encoding: 'utf8'}).split('\n');
  for (const entry of ['scripts/desktop.mjs', 'src/apps/res/Deskonnect.icns', 'tauri-ui/src-tauri/Cargo.lock'])
    assert.ok(files.includes(entry));
  assert.ok(!files.some(f => /(^|\/)(\.git|target|build|node_modules)(\/|$)/.test(f)));
});

test('official portable toolchain builds a Rust program', {
  skip: process.env.DESKONNECT_TEST_DOWNLOADS !== '1' || process.platform !== 'darwin'
}, async t => {
  const dir = await sandbox(t);
  const env = {...process.env, PATH: '/usr/bin:/bin'};
  const manifest = await manifestFor(process.platform, process.arch);
  await installTools(manifest, dir, env);
  await rustTools(manifest, dir, env);
  await writeFile(path.join(dir, 'main.rs'), 'fn main() { println!("portable"); }');
  await writeFile(path.join(dir, 'Cargo.toml'),
    '[package]\nname="hello"\nversion="0.1.0"\nedition="2021"\n[[bin]]\nname="hello"\npath="main.rs"\n');
  const result = execFileSync('cargo', ['run', '--quiet', '--offline'], {cwd: dir, env, encoding: 'utf8'});
  assert.equal(result.trim(), 'portable');
});

test('selects a single panel or plain output for the terminal', () => {
  for (const [isTTY, columns, env, panel, color] of [
    [true, 80, {}, true, true], [true, 80, {NO_COLOR: ''}, true, false],
    [true, 80, {TERM: 'dumb'}, false, false], [true, 80, {CI: '1'}, false, false],
    [false, 80, {}, false, false], [true, 32, {}, false, false]
  ]) {
    let text = '';
    const log = setupLogger({isTTY, columns, rows: 28, write(chunk) { text += chunk; }}, env);
    log.banner();
    log.next();
    log.fail(new Error('falha de teste'));
    assert.equal(log.interactive, panel);
    assert.equal(/\x1b\[[\d;]+m/.test(text), color);
    assert.equal(text.includes('\x1b[?1049l'), panel);
    assert.match(text, /Verificando o ambiente/);
    assert.match(text, /falha de teste/);
    if (!panel) assert.ok(!text.includes('\x1b'));
  }
});

test('refreshes the last five build lines inside one window and restores the terminal', async () => {
  let text = '';
  const log = setupLogger({isTTY: true, columns: 80, rows: 26, write(chunk) { text += chunk; }}, {NO_COLOR: ''});
  log.banner();
  try {
    for (let i = 0; i < 4; i++) log.next();
    for (let i = 0; i < 8; i++) log.output('compile ' + i);
    await new Promise(resolve => setTimeout(resolve, 200));
    const frame = text.split('\x1b[H').at(-1);
    assert.equal(frame.match(/Deskonnect/g)?.length, 1);
    assert.match(frame, /Saída da compilação/);
    assert.match(frame, /3 de 5 concluídas/);
    assert.doesNotMatch(frame, /compile 2/);
    assert.match(frame, /compile 3/);
    assert.match(frame, /compile 7/);
    assert.equal(text.split('\x1b[?1049h').length, 2);
  } finally {
    log.next();
    log.success('/destino');
  }
  assert.match(text.split('\x1b[?1049l').at(-1), /Instalação concluída/);
});
