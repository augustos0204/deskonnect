// SPDX-License-Identifier: MIT
import test from 'node:test';
import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { execFileSync, spawnSync } from 'node:child_process';
import { mkdtemp, mkdir, readFile, readdir, rm, writeFile } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { atLeast, deliver, removeInstallation, download, downloadArchives, installTools, manifestFor, preparedSdkEnvironment, prepareWindowsSdks, prepareWindowsBuildTools, uninstallWindowsBuildTools, rustTools, systemRequirements, windowsBuildEnvironment } from '../install/install.mjs';
import { PassThrough } from 'node:stream';
import { setupLogger as createLogger } from '../install/setup-ui.mjs';

// Terminal Kit decodes real input bytes against TTY-like streams.
function setupLogger(stream, env, task, options = {}) {
  const input = new PassThrough();
  input.isTTY = true;
  input.setRawMode = value => { input.isRaw = value; };
  const output = Object.assign(new PassThrough(), stream);
  return createLogger(output, env, task, {input, ...options});
}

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

test('uses an active Windows developer shell without invoking vswhere', async () => {
  const env = {VSCMD_ARG_TGT_ARCH: 'x64'};
  assert.equal(windowsBuildEnvironment(env, 'x64', () => '', () => assert.fail('unexpected command')), env);
  await prepareWindowsBuildTools(env, 'x64', () => '', () => assert.fail('unexpected command'));
});

test('provisions Windows build tools and verifies the activated compiler and SDK', async () => {
  const installation = 'C:\\Custom VS & SDK';
  const env = {'ProgramFiles(x86)': 'C:\\Program Files (x86)'};
  for (const [arch, existing, compiler] of [
    ['arm64', false, 'ARM64'],
    ['x64', true, 'x86.x64'],
  ]) {
    let installed = false;
    await prepareWindowsBuildTools(env, arch, (_, __, current) => current.INCLUDE ? '' : null,
      (cmd, args, options) => {
        if (cmd.endsWith('vswhere.exe'))
          return {status: 0, stdout: existing || installed ? installation : ''};
        if (cmd === 'cmd.exe')
          return {status: 0, stdout: 'VSCMD_ARG_TGT_ARCH=' + arch + (installed ? '\r\nINCLUDE=sdk' : '')};
        assert.equal(installed, false);
        const flags = existing ? options.env.DESKONNECT_VS_ARGS : args[args.indexOf('--override') + 1];
        assert.ok(flags.includes('Microsoft.VisualStudio.Component.VC.Tools.' + compiler));
        assert.ok(flags.includes('Microsoft.VisualStudio.Component.Windows11SDK.26100'));
        if (existing) {
          assert.ok(cmd.endsWith('powershell.exe'));
          assert.ok(flags.startsWith('modify --installPath "' + installation + '"'));
          assert.ok(!flags.includes('--wait'));
        } else {
          assert.equal(cmd, 'winget.exe');
          assert.ok(args.includes('Microsoft.VisualStudio.2022.BuildTools'));
          assert.ok(flags.includes('--wait'));
        }
        installed = true;
        return {status: 0};
      });
    assert.equal(installed, true);
  }

  for (const status of [3010, 0x8a150109 | 0]) {
    await assert.rejects(() => prepareWindowsBuildTools(env, 'x64', () => null, cmd =>
      cmd.endsWith('vswhere.exe') ? {status: 0, stdout: ''} : {status}), /Reinicie o Windows/);
  }
});

test('activates the matching installation for ordinary and wrong-architecture shells', () => {
  for (const arch of ['x64', 'arm64']) {
    const env = {'ProgramFiles(x86)': 'C:\\Program Files (x86)'};
    if (arch === 'arm64') env.VSCMD_ARG_TGT_ARCH = 'x64';
    const calls = [];
    const activated = windowsBuildEnvironment(env, arch, (cmd, args, current) => {
      if (!current.INCLUDE || (cmd === 'rc' && current.INCLUDE === 'partial')) return null;
      return '';
    }, (cmd, args, options) => {
      calls.push(cmd);
      if (cmd.endsWith('vswhere.exe')) {
        assert.ok(args.includes('-products') && args.includes('*'));
        return {status: 0, stdout: 'C:\\Partial\r\nC:\\VS & Tools\r\n'};
      }
      assert.ok(args.at(-1).includes('-arch=' + arch));
      assert.ok(!args.at(-1).includes('VS & Tools'));
      const include = options.cwd.startsWith('C:\\Partial') ? 'partial' : 'á=b';
      return {status: 0, stdout: 'VSCMD_ARG_TGT_ARCH=' + arch + '\r\nINCLUDE=' + include + '\r\nPath=dev\r\n'};
    });
    assert.equal(calls.length, 3);
    assert.equal(activated.INCLUDE, 'á=b');
    assert.equal(activated.Path, 'dev');
    assert.equal(env.INCLUDE, undefined);
  }
});

test('missing locator or unsuccessful activation preserves environment and gives component-specific install links', () => {
  const env = {};
  for (const failed of ['vswhere.exe', 'cmd.exe']) {
    assert.equal(windowsBuildEnvironment(env, process.arch, () => null, cmd =>
      cmd === failed ? {status: null} : {status: 0, stdout: 'C:\\VS'}), env);
  }
  for (const [tool, link] of [['cl', 'visual-cpp-build-tools'], ['rc', 'windows-sdk/']]) {
    const missing = systemRequirements('win32', env, cmd => cmd === tool ? null : '');
    assert.equal(missing.length, 1);
    assert.ok(missing[0].includes(link));
  }
});

test('captures the real cmd.exe environment after running a batch file under a custom VS path', {
  skip: process.platform !== 'win32'
}, async t => {
  const root = path.join(await sandbox(t), 'VS & SDK');
  const tools = path.join(root, 'Common7', 'Tools');
  await mkdir(tools, {recursive: true});
  await writeFile(path.join(tools, 'VsDevCmd.bat'),
    '@echo off\r\nset "VSCMD_ARG_TGT_ARCH=x64"\r\nset "DESKONNECT_TEST_SDK=loaded=value"\r\n');
  const env = windowsBuildEnvironment({...process.env}, 'x64',
    (cmd, args, current) => current.DESKONNECT_TEST_SDK ? '' : null,
    (cmd, args, options) => cmd.endsWith('vswhere.exe') ? {status: 0, stdout: root} : spawnSync(cmd, args, options));
  assert.equal(env.DESKONNECT_TEST_SDK, 'loaded=value');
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
  const env = {PATH: local + path.delimiter + process.env.PATH};
  await writeFile(path.join(local, 'cmake'), '#!/bin/sh\necho 3.9.0', {mode: 0o755});
  await writeFile(path.join(local, 'ninja'), '#!/bin/sh\necho 1.13', {mode: 0o755});
  const payload = path.join(dir, 'payload');
  await mkdir(payload);
  await writeFile(path.join(payload, 'cmake'), '#!/bin/sh\necho 3.31', {mode: 0o755});
  const bytes = execFileSync('tar', ['-czf', '-', 'cmake'], {cwd: payload});
  const asset = {bin: '.', url: 'https://example.org/cmake.tgz', sha256: createHash('sha256').update(bytes).digest('hex')};
  const calls = [];
  const fetchAsset = url => { calls.push(url.href); return new Response(bytes); };
  await installTools({cmake: asset}, dir, env, undefined, fetchAsset);
  await installTools({cmake: asset}, dir, env, undefined, fetchAsset);
  assert.deepEqual(calls, [asset.url]);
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

test('uninstall checks ownership and lock before service removal and preserves files on cancellation', async t => {
  const dir = await sandbox(t);
  const name = process.platform === 'darwin' ? 'Deskonnect.app' : 'Deskonnect';
  const app = path.join(dir, name);
  const receipt = path.join(dir, '.deskonnect-npm-install.json');
  const lock = path.join(dir, '.deskonnect-install.lock');
  let calls = 0;
  const remove = () => removeInstallation(dir, () => { calls++; });
  await mkdir(app);
  await writeFile(path.join(dir, 'keep'), 'other file');
  await assert.rejects(remove(), /sem registro/);
  await writeFile(receipt, '{"name":".."}');
  await assert.rejects(remove(), /sem registro/);
  await writeFile(receipt, JSON.stringify({name}));
  await mkdir(lock);
  await assert.rejects(remove(), /em andamento/);
  await rm(lock, {recursive: true});
  await assert.rejects(removeInstallation(dir, () => { throw new Error('UAC cancelado'); }), /UAC/);
  assert.equal(calls, 0);
  assert.deepEqual(await readdir(app), []);
  await remove();
  assert.match(await remove(), /Nenhuma instalação/);
  assert.equal(calls, 1);
  assert.deepEqual(await readdir(dir), ['keep']);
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

test('removal retries only an exact Build Tools selector after a missing WinGet match', async () => {
  const calls = [];
  const inventory = (_, args) => {
    assert.ok(args.includes('Microsoft.VisualStudio.Product.BuildTools') && args.includes('-all'));
    return {status: 0, stdout: 'Ferramentas de Build do Visual Studio 2022'};
  };
  const log = {next() {}};
  await uninstallWindowsBuildTools({}, log, inventory, (_, args) => {
    calls.push(args);
    return {status: calls.length === 1 ? 0x8a150014 | 0 : 0};
  });
  assert.deepEqual(calls.map(args => args.slice(0, 4)), [
    ['uninstall', '--id', 'Microsoft.VisualStudio.2022.BuildTools', '--exact'],
    ['uninstall', '--name', 'Ferramentas de Build do Visual Studio 2022', '--exact'],
  ]);
  let attempts = 0;
  await assert.rejects(uninstallWindowsBuildTools({}, log, inventory, () => {
    attempts++;
    return {status: 5};
  }), /código 5/);
  assert.equal(attempts, 1);
  await assert.rejects(uninstallWindowsBuildTools({}, log, inventory, () => ({status: 0x8a150014})), /winget list/);
});

test('Windows maintenance panel uses its own stages, completion and recovery text', () => {
  let text = '';
  const log = setupLogger({isTTY: true, columns: 80, rows: 26, write(chunk) { text += chunk; }}, {NO_COLOR: ''}, {
    heading: 'Preparação do Windows', stages: ['Verificando', 'Preparando'], done: ['Verificado', 'Preparado'],
    successTitle: 'Preparação concluída',
  });
  log.banner();
  log.next();
  log.next();
  log.success('Execute npx deskonnect install.');
  assert.match(text, /Preparação do Windows/);
  const final = text.split('\x1b[?1049l').at(-1);
  assert.match(final, /2 de 2 concluídas/);
  assert.match(final, /Preparação concluída/);
  assert.match(final, /Execute npx deskonnect install/);
  assert.doesNotMatch(final, /Compilando|Aplicativo:/);
});

test('batch transfers overlap, verify each file and abort active siblings on failure', async t => {
  const dir = await sandbox(t);
  const bytes = Buffer.from('archive');
  const assets = ['first', 'second'].map(name => ({
    url: 'https://example.org/' + name, sha256: createHash('sha256').update(bytes).digest('hex')
  }));
  let release;
  const bothStarted = new Promise(resolve => { release = resolve; });
  let started = 0;
  const paths = await downloadArchives(assets, dir, undefined, async () => {
    if (++started === 2) release();
    await bothStarted;
    return new Response(bytes);
  });
  for (const archive of paths) assert.deepEqual(await readFile(archive), bytes);
  let cancelled = false;
  await assert.rejects(downloadArchives(assets, dir, undefined, (url, {signal}) => {
    if (url.pathname === '/first') return new Response(null, {status: 404});
    return new Promise((_, reject) => signal.addEventListener('abort', () => {
      cancelled = true;
      reject(signal.reason);
    }, {once: true}));
  }), /first.*HTTP 404/);
  assert.ok(cancelled);
});

test('renders separate download bars and reports bytes for unknown lengths', () => {
  let text = '';
  const log = setupLogger({isTTY: true, columns: 80, rows: 24, write(chunk) { text += chunk; }}, {NO_COLOR: ''});
  log.banner();
  try {
    log.progress('a.zip', 1048576, 2097152);
    log.progress('b.zip', 3145728, 0);
    log.clearProgress();
    assert.match(text, /█████░░░░░ 50%  1\.0 MiB  a\.zip/);
    assert.match(text, /Baixando  3.0 MiB  b.zip/);
  } finally {
    log.success('output');
  }
});

test('Windows preparation provisions architecture-specific kits and shares validated paths across sessions', async t => {
  const dir = await sandbox(t);
  const env = {LOCALAPPDATA: dir, ProgramFiles: dir, PATH: dir};
  const log = {next() {}};
  for (const arch of ['x64', 'arm64']) {
    const calls = [];
    const packageDir = path.join(dir, 'Microsoft', 'WinGet', 'Packages', 'miurahr.aqtinstall_Microsoft.Winget.Source_test');
    const binary = path.join(packageDir, 'aqt_x64.exe');
    const kits = {qt: path.join(dir, arch, 'Qt'), ssl: path.join(dir, arch, 'SSL')};
    await assert.rejects(preparedSdkEnvironment(env, arch, true), /prepare-windows/);
    const dependencies = {
      provision() {},
      probe() { return "aqt 3.3"; },
      capture() { return '4.0.0\r\n3.5.9\r\n3.5.10\r\n'; },
      async launch(cmd, args) {
        calls.push(args);
        if (args.includes('miurahr.aqtinstall')) {
          await mkdir(packageDir, {recursive: true});
          await writeFile(binary, '');
          throw Object.assign(new Error('No available upgrade found'), {exitCode: 0x8a15002b | 0});
        }
        if (args[0] === 'install-qt') assert.equal(cmd, binary);
      },
      check(current, build) {
        return path.basename(build) === 'initial' ? {configured: true} : {...kits, missing: []};
      }
    };
    await prepareWindowsSdks(env, arch, log, dependencies);
    if (arch === 'x64') assert.equal(calls.shift()[2], 'miurahr.aqtinstall');
    assert.equal(calls.length, 2);
    assert.ok(calls[0].includes(arch === 'x64' ? 'win64_msvc2022_64' : 'win64_msvc2022_arm64'));
    assert.ok(calls[1].includes('ShiningLight.OpenSSL.Dev') && calls[1].includes(arch) && calls[1].includes('3.5.10'));
    const loaded = await preparedSdkEnvironment({...env}, arch, true);
    assert.equal(loaded.OPENSSL_ROOT_DIR, kits.ssl);
    assert.ok(loaded.CMAKE_PREFIX_PATH.split(';').includes(kits.qt));
    assert.ok(loaded.PATH.includes(path.join(kits.qt, 'bin')));
    await prepareWindowsSdks(env, arch, log, {...dependencies, check: () => ({...kits, configured: true, missing: []}),
      launch: () => assert.fail('already prepared')});
    await assert.rejects(prepareWindowsSdks(env, arch, log, {...dependencies, check: (_, build) =>
      ({...kits, configured: true, missing: path.basename(build) === 'final' ? ['erro de validação'] : []})}), /erro de validação/);
    assert.deepEqual(await preparedSdkEnvironment(env, arch, true), loaded);
  }
});

test('discovers existing Qt and vcpkg outside PATH and skips invalid Qt kits before provisioning', async t => {
  const dir = await sandbox(t);
  const env = {LOCALAPPDATA: dir, USERPROFILE: dir, SystemDrive: dir, PATH: ''};
  const qt = path.join(dir, 'Qt', '6.9.3', 'msvc2022_64');
  const incomplete = path.join(dir, 'Qt', '6.10.0', 'msvc2022_64');
  const ssl = path.join(dir, 'vcpkg', 'installed', 'x64-windows');
  for (const kit of [incomplete, qt]) {
    await mkdir(path.join(kit, 'bin'), {recursive: true});
    await writeFile(path.join(kit, 'bin', 'windeployqt.exe'), '');
  }
  await mkdir(path.join(ssl, 'include', 'openssl'), {recursive: true});
  await writeFile(path.join(ssl, 'include', 'openssl', 'ssl.h'), '');
  const checked = [];
  await prepareWindowsSdks(env, 'x64', {next() {}}, {
    provision() {}, launch: () => assert.fail('unexpected install'),
    check(current) {
      const prefixes = (current.CMAKE_PREFIX_PATH || '').split(';');
      checked.push(...prefixes);
      return {configured: true, missing: [], qt: prefixes.includes(qt) && qt, ssl: current.OPENSSL_ROOT_DIR === ssl && ssl};
    }
  });
  assert.ok(checked.indexOf(incomplete) >= 0 && checked.indexOf(incomplete) < checked.indexOf(qt));
  const saved = await preparedSdkEnvironment(env, 'x64', true);
  assert.ok(saved.CMAKE_PREFIX_PATH.split(';').includes(qt));
  assert.equal(saved.OPENSSL_ROOT_DIR, ssl);
});

test('Terminal Kit decodes keyboard, clicks and wheel while timers track wall time', async () => {
  let time = 100, text = '';
  const input = new PassThrough();
  input.isTTY = true;
  input.setRawMode = value => { input.isRaw = value; };
  const log = setupLogger({isTTY: true, columns: 104, rows: 24, write(s) { text += s; }}, {NO_COLOR: ''}, {},
    {input, now: () => time});
  const frame = () => text.split('\x1b[H').at(-1);
  log.banner();
  try {
    log.next();
    for (let i = 0; i < 40; i++) log.output('evento-' + i);
    time += 2200;
    log.next();
    log.output('consulta de SDK');
    time += 5100;
    input.write('\x1b[Z'); // Shift+Tab: select the previous stage
    assert.match(frame(), /evento-39/);
    assert.match(frame(), /7 s no total/);
    assert.match(frame(), /Ambiente verificado +2 s/);
    assert.match(frame(), /Verificando ferramentas e SDKs +5 s/);
    input.write('l');
    assert.match(frame(), /Logs · Verificando o ambiente/);
    input.write('\x1b[<64;60;10M'); // SGR wheel up in the history
    assert.doesNotMatch(frame(), /evento-39/);
    input.write('\x1b[<0;4;7M'); // second stage in the left pane
    assert.match(frame(), /consulta de SDK/);
    const before = frame();
    time += 150;
    await new Promise(resolve => setTimeout(resolve, 180));
    assert.notEqual(frame(), before, 'spinner advances between second ticks');
  } finally {
    log.fail(new Error('SDK ausente'));
  }
  const final = text.split('\x1b[?1049l').at(-1);
  assert.match(final, /✗ Verificando ferramentas e SDKs +5 s/);
  assert.match(final, /Preparando os fontes +—/);
  assert.equal(input.isRaw, false);
  assert.equal(input.listenerCount('data'), 0);
});

test('compile summary retains the failed Ninja target and MSVC error after parallel jobs finish', () => {
  let text = '';
  const input = Object.assign(new PassThrough(), {isTTY: true, setRawMode() {}});
  const log = setupLogger({isTTY: true, rows: 28, columns: 100, write(s) { text += s; }},
    {NO_COLOR: ''}, {}, {input});
  log.banner();
  log.next();
  log.output('FAILED: endpoint.obj');
  log.output('PlaybackContinuity.h(9): error C2589: illegal token');
  for (let i = 0; i < 320; i++) log.output('Building CXX object ' + i);
  log.output('ninja: build stopped: subcommand failed.');
  log.fail(new Error('cmake terminou com código 2'));
  const summary = text.split('\x1b[?1049l').at(-1);
  assert.match(summary, /FAILED: endpoint.obj/);
  assert.match(summary, /error C2589/);
  assert.match(summary, /cmake terminou com código 2/);
});

test('redirected input and CI leave input alone and print readable errors', () => {
  for (const [isTTY, env] of [[false, {}], [true, {CI: '1'}]]) {
    let text = '';
    const input = new PassThrough();
    input.isTTY = isTTY;
    const log = setupLogger({isTTY: true, columns: 100, rows: 28, write(s) { text += s; }}, env, {}, {input});
    log.banner();
    log.next();
    log.fail(new Error('SDK ausente'));
    assert.equal(log.interactive, false);
    assert.doesNotMatch(text, /\x1b/);
    assert.match(text, /SDK ausente/);
    assert.equal(input.listenerCount('data'), 0);
  }
});

test('Ctrl+C from raw keyboard input restores the panel and exits with status 130', () => {
  const script = `
    import {PassThrough} from 'node:stream';
    import {setupLogger} from ${JSON.stringify(new URL('../install/setup-ui.mjs', import.meta.url).href)};
    const input = Object.assign(new PassThrough(), {isTTY: true, setRawMode(value) { this.isRaw = value; }});
    const stream = Object.assign(new PassThrough(), {isTTY: true, columns: 100, rows: 28});
    stream.pipe(process.stdout);
    const log = setupLogger(stream, {NO_COLOR: ''}, {}, {input});
    log.banner();
    log.next();
    process.on('exit', () => process.stderr.write('raw=' + input.isRaw));
    input.write(Buffer.from([3]));
  `;
  const result = spawnSync(process.execPath, ['--input-type=module', '-e', script], {encoding: 'utf8', timeout: 3000});
  assert.equal(result.status, 130, result.stderr);
  assert.match(result.stdout, /\x1b\[\?25h\x1b\[\?1049l/);
  assert.match(result.stderr, /raw=false/);
});

test('audio choice and setup stay inside the terminal panel through the final result', async () => {
  for (const [answer, accepted] of [['s', true], ['n', false], ['\r', false]]) {
    let text = '';
    const input = new PassThrough();
    input.isTTY = true;
    input.setRawMode = value => { input.isRaw = value; };
    const log = setupLogger({isTTY: true, columns: 80, rows: 24, write(s) { text += s; }},
      {NO_COLOR: ''}, {service: true, audio: true}, {input});
    log.banner();
    try {
      for (let i = 0; i < 7; i++) log.next();
      const result = log.askAudio();
      assert.match(text, /virtuais\? \[s\/N\]/);
      assert.doesNotMatch(text, /\x1b\[\?1049l/);
      input.write(answer);
      assert.equal(await result, accepted);
      if (!accepted) log.stageResult('Áudio virtual dispensado');
    } finally { log.success('Aplicativo instalado'); }
    assert.match(text.split('\x1b[?1049l').at(-1), accepted ? /✓ Áudio virtual preparado/ : /✓ Áudio virtual dispensado/);
  }
});
