// SPDX-License-Identifier: MIT
import { spawnSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { createWriteStream, existsSync } from 'node:fs';
import { access, cp, mkdir, mkdtemp, readFile, rename, rm, writeFile } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { pipeline } from 'node:stream/promises';
import { pathToFileURL } from 'node:url';

const here = import.meta.dirname;
function run(command, args, env, cwd, capture = false) {
  const r = spawnSync(command, args, {
    env, cwd, encoding: 'utf8', stdio: capture ? 'pipe' : 'inherit', maxBuffer: 8 * 1024 * 1024
  });
  if (r.error || r.status !== 0)
    throw new Error([command, ...args].join(' ') + ': ' + (r.error?.message ?? r.stderr ?? r.signal ?? r.status));
  return capture ? r.stdout + r.stderr : '';
}

function output(command, args, env) {
  try { return run(command, args, env, undefined, true); } catch { return null; }
}

export function atLeast(text, version) {
  const match = text?.match(/\b(\d+)\.(\d+)(?:\.(\d+))?/);
  if (!match) return false;
  for (const [index, part] of version.split('.').entries()) {
    const delta = Number(match[index + 1] ?? 0) - Number(part);
    if (delta) return delta > 0;
  }
  return true;
}

export async function manifestFor(os, arch) {
  if (!['linux', 'darwin', 'win32'].includes(os) || !['x64', 'arm64'].includes(arch))
    throw new Error('Plataforma sem manifesto: ' + os + '/' + arch);
  return JSON.parse(await readFile(path.join(here, 'manifests', os + '-' + arch + '.json'), 'utf8'));
}

export function systemRequirements(os, env, probe = output) {
  const missing = [];
  const check = (cmd, args, hint) => {
    if (probe(cmd, args, env) === null) missing.push(hint);
  };
  check('tar', ['--version'], 'tar: instale tar (bsdtar no Windows).');
  if (os === 'darwin') {
    check('xcrun', ['--sdk', 'macosx', '--show-sdk-path'], 'SDK macOS: execute xcode-select --install.');
    check('xcrun', ['--find', 'clang++'], 'Clang C++: instale as Xcode Command Line Tools.');
  } else if (os === 'win32') {
    if (env.VSCMD_ARG_TGT_ARCH && env.VSCMD_ARG_TGT_ARCH !== process.arch)
      missing.push('Abra o Developer Command Prompt para ' + process.arch + '.');
    check('cl', ['/?'], 'MSVC C++: abra o Developer Command Prompt da arquitetura selecionada.');
    check('rc', ['/?'], 'Windows SDK: instale o componente do Visual Studio Build Tools.');
  } else {
    check(env.CC || 'cc', ['--version'], 'Compilador C: instale a toolchain de desenvolvimento.');
    check(env.CXX || 'c++', ['--version'], 'Compilador C++20: instale GCC ou Clang.');
    if (probe('pkg-config', ['--version'], env) === null) missing.push('pkg-config: instale pkgconf/pkg-config.');
    else {
      for (const spec of ['gtk+-3.0', 'webkit2gtk-4.1 >= 2.40', 'x11', 'xtst', 'xkbfile', 'xkbcommon',
                          'xkbregistry', 'libei-1.0 >= 1.3', 'libportal >= 0.9.1'])
        check('pkg-config', ['--exists', spec], spec + ': instale o pacote de desenvolvimento da distribuição.');
    }
  }
  return missing;
}

export async function download(asset, filename, fetchAsset = fetch) {
  const url = new URL(asset.url);
  if (url.protocol !== 'https:' || !/^[a-f0-9]{64}$/.test(asset.sha256))
    throw new Error('URL ou SHA-256 inválido no manifesto.');
  const response = await fetchAsset(url, {signal: AbortSignal.timeout(600_000)});
  if (!response.ok || !response.body || (response.url && !response.url.startsWith('https://')))
    throw new Error('Falha no download de ' + url + ' (HTTP ' + response.status + ')');
  const hash = createHash('sha256');
  await pipeline(response.body, async function* (chunks) {
    for await (const chunk of chunks) { hash.update(chunk); yield chunk; }
  }, createWriteStream(filename, {flags: 'wx'}));
  if (hash.digest('hex') !== asset.sha256) throw new Error('SHA-256 incorreto: ' + url);
}

async function extractTool(asset, dir, env, extractor) {
  await mkdir(dir);
  const archive = path.join(dir, path.basename(new URL(asset.url).pathname));
  console.log('Baixando ' + asset.url);
  await download(asset, archive);
  if (extractor === 'tar') run('tar', ['-xf', archive], env, dir);
  else run('cmake', ['-E', 'tar', 'xf', archive], env, dir);
  await rm(archive);
}

function prepend(env, dir) {
  const key = Object.keys(env).find(k => k.toUpperCase() === 'PATH') || 'PATH';
  env[key] = dir + path.delimiter + (env[key] || '');
}

export async function installTools(manifest, work, env, extract = extractTool) {
  for (const [name, minimum] of [['cmake', '3.24'], ['ninja', '1.10']]) {
    if (atLeast(output(name, ['--version'], env), minimum)) continue;
    const dir = path.join(work, name);
    await extract(manifest[name], dir, env, name === 'cmake' ? 'tar' : 'cmake');
    prepend(env, path.join(dir, manifest[name].bin));
    if (!atLeast(output(name, ['--version'], env), minimum)) throw new Error('Ferramenta incompatível: ' + name);
  }
}

export async function rustTools(manifest, work, env) {
  const rust = output('rustc', ['-vV'], env);
  if (rust?.includes('host: ' + manifest.host) && atLeast(rust, '1.90') && atLeast(output('cargo', ['--version'], env), '1.90'))
    return;
  const prefix = path.join(work, 'rust');
  for (const [index, asset] of manifest.rust.entries()) {
    const dir = path.join(work, 'component-' + index);
    await extractTool(asset, dir, env, 'cmake');
    // Official standalone archives put the relocatable prefix inside their component directory.
    await cp(path.join(dir, asset.component), prefix, {recursive: true, verbatimSymlinks: true});
    await rm(dir, {recursive: true});
  }
  prepend(env, path.join(prefix, 'bin'));
  env.RUSTC = path.join(prefix, 'bin', process.platform === 'win32' ? 'rustc.exe' : 'rustc');
  if (!output('rustc', ['-vV'], env)?.includes('host: ' + manifest.host))
    throw new Error('Rust incompatível com ' + manifest.host);
}

export async function deliver(source, destination, name) {
  const target = path.join(destination, name);
  const receipt = path.join(destination, '.deskonnect-npm-install.json');
  const lock = path.join(destination, '.deskonnect-install.lock');
  try {
    await mkdir(lock);
  } catch (error) {
    if (error.code === 'EEXIST') throw new Error('Instalação em andamento ou interrompida: ' + lock);
    throw error;
  }
  let previous = false;
  try {
    const registered = JSON.stringify({name});
    if (existsSync(target) || existsSync(receipt)) {
      const owned = await readFile(receipt, 'utf8').catch(() => '');
      if (owned !== registered) throw new Error('Destino já existe sem registro do instalador: ' + target);
    }
    const next = path.join(lock, 'next');
    await cp(source, next, {recursive: true, verbatimSymlinks: true});
    if (existsSync(target)) {
      await rename(target, path.join(lock, 'previous'));
      previous = true;
    }
    try {
      if (!existsSync(receipt)) await writeFile(receipt, registered, {flag: 'wx'});
      await rename(next, target);
    } catch (err) {
      if (previous) await rename(path.join(lock, 'previous'), target);
      throw err;
    }
    previous = false;
  } finally {
    // Preserve the previous copy if even rollback fails.
    if (!previous || !existsSync(path.join(lock, 'previous'))) await rm(lock, {recursive: true, force: true});
  }
  console.log('Deskonnect instalado em ' + target);
}

async function main() {
  if (Number(process.versions.node.split('.')[0]) < 22)
    throw new Error('O instalador requer Node.js 22 ou superior.');
  const os = process.platform;
  const manifest = await manifestFor(os, process.arch);
  if (os === 'linux' && !process.report.getReport().header.glibcVersionRuntime)
    throw new Error('O manifesto Linux requer glibc (GNU).');
  const destination = process.env.INIT_CWD;
  if (!destination || !path.isAbsolute(destination))
    throw new Error('Execute npm install a partir da pasta de destino (INIT_CWD ausente).');
  const env = {...process.env, CMAKE_GENERATOR: 'Ninja'};
  if (os === 'win32') {
    env.CC ||= 'cl';
    env.CXX ||= 'cl';
  }
  const missing = systemRequirements(os, env);
  const work = await mkdtemp(path.join(tmpdir(), 'deskonnect-install-'));
  try {
    if (missing.length === 0 || (atLeast(output('cmake', ['--version'], env), '3.24')
                                 && atLeast(output('ninja', ['--version'], env), '1.10'))) {
      await installTools(manifest, work, env);
      const probe = spawnSync('cmake', ['-S', path.join(here, 'probe'), '-B', path.join(work, 'probe')], {env, encoding: 'utf8'});
      const report = (probe.stdout || '') + (probe.stderr || '');
      missing.push(...Array.from(report.matchAll(/^-- MISSING: (.+)$/gm), match => match[1]));
      if (probe.status !== 0) missing.push(report.trim() || 'Falha ao configurar o compilador e o SDK.');
    } else {
      missing.push('A verificação do SDK Qt e do OpenSSL será concluída após corrigir os requisitos acima.');
    }
    if (missing.length) throw new Error('Pré-requisitos para ' + os + '/' + process.arch + ':\n- ' + missing.join('\n- '));
    await rustTools(manifest, work, env);
    const source = path.join(work, 'source');
    await mkdir(source);
    run('tar', ['-xzf', path.join(here, 'source.tar.gz')], env, source);
    if (os === 'linux') {
      const include = path.join(here, 'probe', 'linux-x11.cmake');
      run(process.execPath, [process.env.npm_execpath, 'run', 'configure', '--',
        '-DCMAKE_PROJECT_deskonnect_INCLUDE=' + include], env, source);
    }
    run(process.execPath, [process.env.npm_execpath, 'run', 'build'], env, source);
    const bundle = os === 'darwin';
    const prefix = path.join(source, 'build/desktop/npm', bundle ? 'Deskonnect.app' : '');
    const bin = path.join(prefix, bundle ? 'Contents/MacOS' : os === 'linux' ? 'bin' : '');
    const executables = ['deskonnect-desktop', 'deskonnect-core', bundle ? 'Deskonnect' : 'deskonnect'];
    if (os === 'win32') executables.push('deskonnect-daemon');
    for (const name of executables)
      await access(path.join(bin, name + (os === 'win32' ? '.exe' : '')));
    await deliver(prefix, destination, bundle ? 'Deskonnect.app' : 'Deskonnect');
  } finally {
    await rm(work, {recursive: true, force: true});
  }
}

if (process.argv[1] && import.meta.url === pathToFileURL(path.resolve(process.argv[1])).href)
  main().catch(error => { console.error('Deskonnect: ' + error.message); process.exitCode = 1; });
