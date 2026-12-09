// SPDX-License-Identifier: MIT
import {stopLocalProcesses} from './stop-local.mjs';
import { spawn, spawnSync } from 'node:child_process';
import { createInterface } from 'node:readline';
import { createHash, randomUUID } from 'node:crypto';
import { createWriteStream, existsSync } from 'node:fs';
import { access, cp, mkdir, mkdtemp, readFile, readdir, rename, rm, stat, writeFile } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { pipeline } from 'node:stream/promises';

const here = import.meta.dirname;
const windowsSetupCommand = 'npx deskonnect prepare-windows';
export async function command(cmd, args, env, cwd, log) {
  if (!log?.interactive) return run(cmd, args, env, cwd);
  const result = await streamProcess(cmd, args, {env, cwd}, log);
  if (result.error) throw result.error;
  if (result.status !== 0) throw Object.assign(new Error(cmd + ' terminou com ' + (result.signal || 'código ' + result.status)), {exitCode: result.status});
}

function streamProcess(cmd, args, options, log) {
  // Raw TTY input belongs to the panel. Forward cancellation to this operation's
  // process tree, including compiler workers that do not read the terminal.
  const group = log.interactive && process.platform !== 'win32';
  const child = spawn(cmd, args, {windowsHide: true, ...options, detached: group,
    stdio: [log.interactive ? 'ignore' : 'inherit', 'pipe', 'pipe']});
  const stop = () => {
    if (!child.pid || child.exitCode !== null || child.signalCode !== null) return;
    if (group) {
      try { process.kill(-child.pid, 'SIGTERM'); } catch (error) { if (error.code !== 'ESRCH') throw error; }
    } else {
      spawnSync(path.join(process.env.SystemRoot || 'C:\\Windows', 'System32', 'taskkill.exe'), ['/PID', String(child.pid), '/T', '/F'], {windowsHide: true, stdio: 'ignore'});
    }
  };
  if (log.interactive) {
    process.once('exit', stop);
    child.once('close', () => process.off('exit', stop));
  }
  for (const input of [child.stdout, child.stderr])
    createInterface({input, crlfDelay: Infinity}).on('line', line => log.output(line));
  return new Promise(resolve => {
    child.once('error', error => resolve({error, status: null}));
    child.once('close', (status, signal) => resolve({status, signal}));
  });
}

function run(command, args, env, cwd, capture = false) {
  const r = spawnSync(command, args, {
    env, cwd, windowsHide: true, encoding: 'utf8', stdio: capture ? 'pipe' : 'inherit', maxBuffer: 8 * 1024 * 1024
  });
  if (r.error || r.status !== 0)
    throw Object.assign(new Error([command, ...args].join(' ') + ': ' + (r.error?.message || r.stderr?.trim() || (r.signal ? 'sinal ' + r.signal : 'código de saída ' + r.status))), {exitCode: r.status});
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

function windowsToolGaps(env, arch, probe) {
  const missing = [];
  if (env.VSCMD_ARG_TGT_ARCH && env.VSCMD_ARG_TGT_ARCH !== arch)
    missing.push('Ambiente MSVC configurado para ' + env.VSCMD_ARG_TGT_ARCH + '. Selecione o destino ' + arch + '.');
  if (probe('cl', ['/?'], env) === null)
    missing.push('MSVC C++ indisponível. No Visual Studio Installer, selecione "Desenvolvimento para desktop com C++" e as ferramentas MSVC para ' + arch + '.\nhttps://visualstudio.microsoft.com/visual-cpp-build-tools/');
  if (probe('rc', ['/?'], env) === null)
    missing.push('Windows SDK indisponível. Em Visual Studio Installer > Componentes individuais, selecione Windows SDK, ou use o instalador oficial.\nhttps://developer.microsoft.com/en-us/windows/downloads/windows-sdk/');
  return missing;
}

function visualStudioInstallerDir(env) {
  const programFiles = env['ProgramFiles(x86)'] || env.ProgramFiles;
  return programFiles && path.win32.join(programFiles, 'Microsoft Visual Studio', 'Installer');
}

function visualStudioValues(env, execute, locatorArgs) {
  const installer = visualStudioInstallerDir(env);
  const locators = ['vswhere.exe'];
  if (installer) locators.unshift(path.win32.join(installer, 'vswhere.exe'));
  for (const locator of locators) {
    const result = execute(locator, locatorArgs, {env, encoding: 'utf8', windowsHide: true});
    if (result.status === 0)
      return result.stdout.split(/\r?\n/).map(line => line.trim()).filter(Boolean);
  }
  return [];
}

function visualStudioPaths(env, execute) {
  return visualStudioValues(env, execute, ['-products', '*', '-sort', '-utf8', '-property', 'installationPath'])
    .filter(path.win32.isAbsolute);
}

export function windowsBuildEnvironment(env, arch, probe = output, execute = spawnSync) {
  if (!['x64', 'arm64'].includes(arch)) throw new Error('Arquitetura Windows sem manifesto: ' + arch);
  let best = env;
  let gaps = windowsToolGaps(env, arch, probe).length;
  if (!gaps) return best;

  for (const root of visualStudioPaths(env, execute)) {
    // Keep installation paths out of cmd syntax. /u preserves Unicode in the output of SET.
    const cwd = path.win32.join(root, 'Common7', 'Tools');
    const result = execute(env.ComSpec || 'cmd.exe',
      ['/d', '/u', '/v:off', '/c', 'call .\\VsDevCmd.bat -no_logo -arch=' + arch + ' >nul & set'],
      {env, cwd, encoding: 'utf16le', windowsVerbatimArguments: true, windowsHide: true});
    if (result.status !== 0) continue;
    const candidate = Object.fromEntries(result.stdout.split(/\r?\n/).flatMap(line => {
      const split = line.indexOf('=');
      return split > 0 ? [[line.slice(0, split), line.slice(split + 1)]] : [];
    }));
    if (candidate.VSCMD_ARG_TGT_ARCH !== arch) continue;
    const remaining = windowsToolGaps(candidate, arch, probe).length;
    if (remaining < gaps) {
      best = candidate;
      gaps = remaining;
      if (!gaps) return best;
    }
  }
  return best;
}

export async function prepareWindowsBuildTools(env, arch, probe = output, execute = spawnSync, log) {
  const launch = log ? (cmd, args, opts) => streamProcess(cmd, args, opts, log) : execute;
  const check = () => windowsToolGaps(windowsBuildEnvironment(env, arch, probe, execute), arch, probe);
  if (!check().length) return;

  const compiler = arch === 'arm64' ? 'ARM64' : 'x86.x64';
  const components = [
    '--add', 'Microsoft.VisualStudio.Workload.VCTools',
    '--add', 'Microsoft.VisualStudio.Component.VC.Tools.' + compiler,
    '--add', 'Microsoft.VisualStudio.Component.Windows11SDK.26100',
  ];
  const [installation] = visualStudioPaths(env, execute);
  let result;
  if (installation) {
    const installer = visualStudioInstallerDir(env);
    if (!installer) throw new Error('Não foi possível localizar setup.exe do Visual Studio Installer.');
    const powershell = path.win32.join(env.SystemRoot || 'C:\\Windows',
      'System32', 'WindowsPowerShell', 'v1.0', 'powershell.exe');
    const setupArgs = ['modify', '--installPath', '"' + path.win32.resolve(installation) + '"',
      ...components, '--passive', '--norestart'];
    // Keep the local installation path out of PowerShell source and wait for the elevated installer.
    result = await launch(powershell, ['-NoProfile', '-NonInteractive', '-Command',
      "$ErrorActionPreference = 'Stop'; " +
      '$process = Start-Process -FilePath $env:DESKONNECT_VS_SETUP -ArgumentList $env:DESKONNECT_VS_ARGS ' +
      '-WorkingDirectory $env:SystemRoot -Verb RunAs -Wait -PassThru; exit $process.ExitCode'], {
      env: {...env, DESKONNECT_VS_SETUP: path.win32.join(installer, 'setup.exe'),
        DESKONNECT_VS_ARGS: setupArgs.join(' ')},
      stdio: 'inherit',
    });
  } else {
    result = await launch(wingetPath(env), ['install', '--id', 'Microsoft.VisualStudio.2022.BuildTools',
      '--exact', '--source', 'winget', '--no-upgrade',
      '--override', ['--wait', '--passive', '--norestart', ...components].join(' '),
      '--accept-package-agreements', '--accept-source-agreements'], {env, stdio: 'inherit'});
  }

  checkWindowsResult(result);
  const missing = check();
  if (missing.length) throw new Error(missing.join('\n'));
}

function wingetPath(env) {
  return env.LOCALAPPDATA
      ? path.win32.join(env.LOCALAPPDATA, 'Microsoft', 'WindowsApps', 'winget.exe')
      : 'winget.exe';
}

function checkWindowsResult(result) {
  if (result.error?.code === 'ENOENT')
    throw new Error('Ferramenta indisponível: ' + (result.error.path || 'WinGet') + '. Verifique o App Installer do Windows.');
  const status = result.status >>> 0;
  if (result.status === 3010 || status === 0x8a150109 || status === 0x8a15010a)
    throw new Error('Reinicie o Windows e execute a preparação novamente.');
  if (result.error || result.status !== 0)
    throw new Error('Falha na operação dos Build Tools: ' +
      (result.error?.message || result.signal || 'código ' + result.status));
}

function probeSdks(env, build) {
  const result = spawnSync('cmake', ['-S', path.join(here, 'probe'), '-B', build], {env, encoding: 'utf8'});
  const report = (result.stdout || '') + (result.stderr || '');
  const missing = Array.from(report.matchAll(/^-- MISSING: (.+)$/gm), m => m[1].trim());
  if (result.status !== 0) missing.push(report.trim() || result.error?.message || 'Falha ao configurar o compilador e o SDK.');
  return {missing, configured: result.status === 0, qt: report.match(/^-- QT_KIT: (.+)$/m)?.[1].trim(),
    ssl: report.match(/^-- SSL_KIT: (.+)$/m)?.[1].trim()};
}

function sdkDirectory(env, arch) {
  return path.join(env.LOCALAPPDATA, 'Deskonnect', 'sdk', arch);
}

function applySdkPaths(env, {qt, ssl}) {
  const result = {...env};
  const prefixes = [qt, ssl].filter(Boolean);
  if (prefixes.length)
    result.CMAKE_PREFIX_PATH = [...prefixes, env.CMAKE_PREFIX_PATH].filter(Boolean).join(';');
  for (const root of prefixes) prepend(result, path.join(root, 'bin'));
  if (ssl) result.OPENSSL_ROOT_DIR = ssl;
  return result;
}

export async function preparedSdkEnvironment(env, arch, required = false) {
  if (!env.LOCALAPPDATA) throw new Error('LOCALAPPDATA indisponível.');
  try {
    const kits = JSON.parse(await readFile(path.join(sdkDirectory(env, arch), 'kits.json'), 'utf8'));
    if (![kits?.qt, kits?.ssl].every(root => typeof root === 'string' && path.isAbsolute(root)))
      throw new Error('Caminhos de SDK inválidos.');
    return applySdkPaths(env, kits);
  } catch (error) {
    if (!required && (error.code === 'ENOENT' || error instanceof SyntaxError || error.message === 'Caminhos de SDK inválidos.')) return env;
    throw new Error('Prepare os SDKs primeiro com npx deskonnect prepare-windows. ' + error.message);
  }
}

async function findAqt(env, probe) {
  const roots = [path.join(env.LOCALAPPDATA, 'Microsoft', 'WinGet')];
  if (env.ProgramFiles) roots.push(path.join(env.ProgramFiles, 'WinGet'));
  const pathKey = Object.keys(env).find(key => key.toUpperCase() === 'PATH');
  const dirs = (env[pathKey] || '').split(path.delimiter)
    .map(dir => dir.replace(/^"|"$/g, '')).filter(dir => path.isAbsolute(dir));
  for (const root of roots) {
    dirs.push(path.join(root, 'Links'));
    const packages = path.join(root, 'Packages');
    const entries = await readdir(packages, {withFileTypes: true}).catch(error => {
      if (error.code === 'ENOENT' || error.code === 'EACCES') return [];
      throw error;
    });
    for (const entry of entries) {
      if (entry.isDirectory() && /^miurahr\.aqtinstall(?:_|$)/i.test(entry.name))
        dirs.push(path.join(packages, entry.name));
    }
  }
  for (const dir of new Set(dirs)) {
    for (const name of ['aqt.exe', 'aqt_x64.exe', 'miurahr.aqtinstall.exe']) {
      const file = path.join(dir, name);
      if ((await stat(file).catch(() => undefined))?.isFile() && probe(file, ['version'], env) !== null) return file;
    }
  }
}

async function qtInstallations(roots, kitName) {
  const kits = [];
  for (const root of new Set(roots)) {
    const versions = await readdir(root).catch(error => {
      if (['ENOENT', 'ENOTDIR', 'EACCES'].includes(error.code)) return [];
      throw error;
    });
    for (const version of versions.filter(name => /^6\.\d+\.\d+$/.test(name))
      .sort((a, b) => b.localeCompare(a, 'en', {numeric: true}))) {
      kits.push(path.join(root, version, kitName));
    }
  }
  return kits;
}

export async function prepareWindowsSdks(env, arch, log, {
  check = probeSdks, launch = command, capture = run, provision = installTools, probe = output
} = {}) {
  if (!env.LOCALAPPDATA) throw new Error('LOCALAPPDATA indisponível.');
  const dir = sdkDirectory(env, arch);
  const work = await mkdtemp(path.join(tmpdir(), 'deskonnect-sdk-'));
  try {
    env = await preparedSdkEnvironment({...env, CC: env.CC || 'cl', CXX: env.CXX || 'cl', CMAKE_GENERATOR: 'Ninja'}, arch);
    await provision(await manifestFor('win32', arch), work, env, log);
    const qtVersion = '6.9.3';
    const arm = arch === 'arm64';
    const qtArch = arm ? 'win64_msvc2022_arm64' : 'win64_msvc2022_64';
    const qtDir = path.join(dir, 'Qt');
    const qt = path.join(qtDir, qtVersion, qtArch.replace('win64_', ''));
    const sslDirs = ['OpenSSL', arm ? 'OpenSSL-Win64-ARM' : 'OpenSSL-Win64'].map(name =>
      path.join(env.ProgramFiles || 'C:\\Program Files', name));
    const installedSsl = () => sslDirs.find(root => existsSync(path.join(root, 'include', 'openssl', 'ssl.h')));
    const initial = check(env, path.join(work, 'initial'));
    if (!initial.configured) throw new Error(initial.missing.join('\n'));
    const pathKey = Object.keys(env).find(key => key.toUpperCase() === 'PATH');
    const binRoots = (env[pathKey] || '').split(path.delimiter)
      .map(dir => dir.replace(/^"|"$/g, '')).filter(dir => path.isAbsolute(dir) && path.basename(dir).toLowerCase() === 'bin')
      .map(dir => path.dirname(dir));
    const vcpkg = [env.VCPKG_ROOT, env.USERPROFILE && path.join(env.USERPROFILE, 'vcpkg')].filter(Boolean)
      .map(root => path.join(root, 'installed', arch + '-windows'));
    const qtRoots = [qtDir, path.join(env.SystemDrive || 'C:', path.sep, 'Qt')];
    const qtCandidates = initial.qt ? [] : [env.QTDIR, ...binRoots, ...await qtInstallations(qtRoots, path.basename(qt))];
    let attempt = 0;
    for (const [key, roots, marker] of [
      ['qt', qtCandidates, 'bin/windeployqt.exe'],
      ['ssl', [...vcpkg, ...sslDirs, ...binRoots], 'include/openssl/ssl.h']
    ]) {
      for (const root of new Set(roots)) {
        if (initial[key]) break;
        if (!root || !existsSync(path.join(root, marker))) continue;
        const result = check(applySdkPaths(env, {[key]: root}), path.join(work, 'candidate-' + ++attempt));
        if (result.configured && result[key]) initial[key] = result[key];
      }
      if (initial[key]) log.output?.('Reutilizando ' + (key === 'qt' ? 'Qt' : 'OpenSSL') + ': ' + initial[key]);
    }
    const winget = wingetPath(env);
    const install = (id, args) => launch(winget, ['install', '--id', id, '--exact', '--source', 'winget',
      '--accept-package-agreements', '--accept-source-agreements', ...args], env, work, log);
    log.next();
    if (!initial.qt) {
      let aqt = await findAqt(env, probe);
      if (!aqt) {
        try {
          await install('miurahr.aqtinstall', ['--scope', 'user', '--architecture', 'x64']);
        } catch (error) {
          // WinGet reports an existing current package as UPDATE_NOT_APPLICABLE.
          if ((error.exitCode >>> 0) !== 0x8a15002b) throw error;
        }
        aqt = await findAqt(env, probe);
      }
      if (!aqt) throw new Error('Executável do aqt não localizado após a instalação pelo WinGet. ' +
        'Confira winget list --id miurahr.aqtinstall --exact. Se estiver em uma pasta personalizada, ' +
        'adicione essa pasta ao PATH e repita npx deskonnect prepare-windows.');
      await launch(aqt, ['install-qt', arm ? 'windows_arm64' : 'windows', 'desktop', qtVersion, qtArch,
        '--outputdir', qtDir], env, work, log);
    }
    log.next();
    if (!initial.ssl) {
      const id = 'ShiningLight.OpenSSL.Dev';
      const versions = capture(winget, ['show', '--id', id, '--exact', '--source', 'winget', '--versions',
        '--accept-source-agreements'], env, work, true);
      const available = [...versions.matchAll(/^\s*(3\.\d+\.\d+)\s*$/gm)].map(m => m[1]);
      available.sort((a, b) => b.localeCompare(a, 'en', {numeric: true}));
      if (!available.length) throw new Error('WinGet não encontrou uma versão 3.x de ' + id + '.');
      await install(id, ['--architecture', arch, '--version', available[0]]);
    }
    log.next();
    const configured = applySdkPaths(env, {qt: initial.qt || qt, ssl: initial.ssl || installedSsl()});
    const verified = check(configured, path.join(work, 'final'));
    if (verified.missing.length || !verified.qt || !verified.ssl)
      throw new Error('Falha na validação dos SDKs pelo CMake.\n' + verified.missing.join('\n'));
    await mkdir(dir, {recursive: true});
    const staging = path.join(dir, randomUUID() + '.tmp');
    try {
      await writeFile(staging, JSON.stringify({qt: verified.qt, ssl: verified.ssl}));
      await rename(staging, path.join(dir, 'kits.json'));
    } finally {
      await rm(staging, {force: true});
    }
  } finally {
    await rm(work, {recursive: true, force: true});
  }
}

export async function uninstallWindowsBuildTools(env, log, execute = spawnSync, launch = streamProcess) {
  const names = visualStudioValues(env, execute, ['-all', '-products', 'Microsoft.VisualStudio.Product.BuildTools',
    '-version', '[17.0,18.0)', '-utf8', '-property', 'displayName']);
  const candidates = [['--id', 'Microsoft.VisualStudio.2022.BuildTools']];
  for (const name of new Set([...names, 'Ferramentas de Build do Visual Studio 2022', 'Visual Studio Build Tools 2022']))
    candidates.push(['--name', name]);
  log.next();
  for (const selector of candidates) {
    const result = await launch(wingetPath(env), ['uninstall', ...selector, '--exact', '--disable-interactivity'],
      {env}, log);
    if ((result.status >>> 0) === 0x8a150014) continue; // No installed package matched this exact selector.
    checkWindowsResult(result);
    return;
  }
  throw new Error('Build Tools 2022 não localizado pelo WinGet. Confira o nome e o ID com winget list --name "Visual Studio".');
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
    const gaps = windowsToolGaps(env, process.arch, probe);
    if (gaps.length) {
      gaps[gaps.length - 1] += '\nPara instalar os componentes do Visual Studio, execute no PowerShell:\n' + windowsSetupCommand;
      missing.push(...gaps);
    }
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

export async function download(asset, filename, fetchAsset = fetch, onProgress, signal) {
  const url = new URL(asset.url);
  if (url.protocol !== 'https:' || !/^[a-f0-9]{64}$/.test(asset.sha256))
    throw new Error('URL ou SHA-256 inválido no manifesto.');
  const timeout = AbortSignal.timeout(600_000);
  const response = await fetchAsset(url, {signal: signal ? AbortSignal.any([timeout, signal]) : timeout});
  if (!response.ok || !response.body || (response.url && !response.url.startsWith('https://')))
    throw new Error('Falha no download de ' + url + ' (HTTP ' + response.status + ')');
  const hash = createHash('sha256');
  const total = response.headers.get('content-encoding') ? 0 : Number(response.headers.get('content-length'));
  let received = 0;
  await pipeline(response.body, async function* (chunks) {
    for await (const chunk of chunks) {
      hash.update(chunk);
      received += chunk.length;
      onProgress?.(received, total);
      yield chunk;
    }
  }, createWriteStream(filename, {flags: 'wx'}));
  if (hash.digest('hex') !== asset.sha256) throw new Error('SHA-256 incorreto: ' + url);
}

export async function downloadArchives(assets, work, log, fetchAsset = fetch) {
  const controller = new AbortController();
  const results = await Promise.allSettled(assets.map(async asset => {
    const name = path.basename(new URL(asset.url).pathname);
    const archive = path.join(work, name);
    try {
      log?.output('Baixando ' + name);
      log?.progress(name, 0, 0);
      await download(asset, archive, fetchAsset, (received, total) => log?.progress(name, received, total), controller.signal);
      log?.output('SHA-256 verificado: ' + name);
      return archive;
    } catch (cause) {
      if (!controller.signal.aborted)
        controller.abort(new Error('Falha no download de ' + name + ': ' + cause.message, {cause}));
      throw controller.signal.reason;
    }
  }));
  log?.clearProgress();
  const failure = results.find(result => result.status === 'rejected');
  if (failure) throw failure.reason;
  return results.map(result => result.value);
}

async function extractTool(archive, dir, env, extractor, log) {
  await mkdir(dir);
  if (extractor === 'tar') await command('tar', ['-xf', archive], env, dir, log);
  else await command('cmake', ['-E', 'tar', 'xf', archive], env, dir, log);
  await rm(archive);
}

function prepend(env, dir) {
  const key = Object.keys(env).find(k => k.toUpperCase() === 'PATH') || 'PATH';
  env[key] = dir + path.delimiter + (env[key] || '');
}

export async function installTools(manifest, work, env, log, fetchAsset = fetch, minimumCmake = '3.24') {
  const missing = [['cmake', minimumCmake], ['ninja', '1.10']].filter(([name, minimum]) =>
    !atLeast(output(name, ['--version'], env), minimum));
  const archives = await downloadArchives(missing.map(([name]) => manifest[name]), work, log, fetchAsset);
  // Ninja uses CMake to extract its zip, including the CMake just downloaded.
  for (const [index, [name, minimum]] of missing.entries()) {
    const dir = path.join(work, name);
    await extractTool(archives[index], dir, env, name === 'cmake' ? 'tar' : 'cmake', log);
    prepend(env, path.join(dir, manifest[name].bin));
    if (!atLeast(output(name, ['--version'], env), minimum)) throw new Error('Ferramenta incompatível: ' + name);
  }
}

export async function rustTools(manifest, work, env, log) {
  const rust = output('rustc', ['-vV'], env);
  if (rust?.includes('host: ' + manifest.host) && atLeast(rust, '1.90') && atLeast(output('cargo', ['--version'], env), '1.90'))
    return;
  const archives = await downloadArchives(manifest.rust, work, log);
  const prefix = path.join(work, 'rust');
  for (const [index, asset] of manifest.rust.entries()) {
    const dir = path.join(work, 'component-' + index);
    await extractTool(archives[index], dir, env, 'cmake', log);
    // Official standalone archives put the relocatable prefix inside their component directory.
    await cp(path.join(dir, asset.component), prefix, {recursive: true, verbatimSymlinks: true});
    await rm(dir, {recursive: true});
  }
  prepend(env, path.join(prefix, 'bin'));
  env.RUSTC = path.join(prefix, 'bin', process.platform === 'win32' ? 'rustc.exe' : 'rustc');
  if (!output('rustc', ['-vV'], env)?.includes('host: ' + manifest.host))
    throw new Error('Rust incompatível com ' + manifest.host);
}

async function lockInstallation(destination) {
  const lock = path.join(destination, '.deskonnect-install.lock');
  try {
    await mkdir(lock);
  } catch (error) {
    if (error.code === 'EEXIST') throw new Error('Instalação em andamento ou interrompida: ' + lock);
    throw error;
  }
  return lock;
}

export async function deliver(source, destination, name) {
  const target = path.join(destination, name);
  const receipt = path.join(destination, '.deskonnect-npm-install.json');
  const lock = await lockInstallation(destination);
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
  return target;
}

export async function removeInstallation(destination, beforeRemove) {
  const name = process.platform === 'darwin' ? 'Deskonnect.app' : 'Deskonnect';
  const target = path.join(destination, name);
  const receipt = path.join(destination, '.deskonnect-npm-install.json');
  const lock = await lockInstallation(destination);
  try {
    let registered;
    try {
      registered = await readFile(receipt, 'utf8');
    } catch (error) {
      if (error.code !== 'ENOENT') throw error;
      if (!existsSync(target)) return 'Nenhuma instalação local nesta pasta.';
    }
    if (registered !== JSON.stringify({name}))
      throw new Error('Destino sem registro válido do instalador: ' + target);
    if (beforeRemove) await beforeRemove();
    await stopLocalProcesses(target);
    await rm(target, {recursive: true, force: true});
    await rm(receipt);
    return 'Aplicativo removido de ' + destination;
  } finally {
    await rm(lock, {recursive: true});
  }
}

async function serviceFiles(stage) {
  const files = [];
  async function collect(dir, prefix) {
    for (const entry of await readdir(dir, {withFileTypes: true})) {
      const name = prefix + entry.name;
      const source = path.join(dir, entry.name);
      if (entry.isDirectory()) {
        await collect(source, name + '/');
      } else if (entry.isFile() && (/\.dll$/i.test(name) || /^deskonnect-(daemon|core)\.exe$/i.test(name))) {
        const sha256 = createHash('sha256').update(await readFile(source)).digest('hex');
        files.push({name, source, sha256});
      }
    }
  }
  await collect(stage, '');
  for (const name of ['deskonnect-daemon.exe', 'deskonnect-core.exe'])
    if (!files.some(file => file.name === name)) throw new Error('Arquivo do serviço ausente: ' + name);
  return files;
}

async function manageWindowsService(mode, manifest, digest, env, log, launch) {
  const system = path.join(env.SystemRoot, 'System32');
  const powershell = path.join(system, 'WindowsPowerShell', 'v1.0', 'powershell.exe');
  const helper = await readFile(path.join(here, 'windows-service.ps1'), 'utf8');
  const quote = value => "'" + value.replaceAll("'", "''") + "'";
  // Freeze the operation, reviewed helper and manifest digest before requesting elevation.
  const script = `$ErrorActionPreference = 'Stop'
$env:PSModulePath = [IO.Path]::Combine($PSHOME, 'Modules')
$env:Path = [Environment]::SystemDirectory
${helper}
$root = Join-Path ([Environment]::GetFolderPath('ProgramFiles')) 'Deskonnect CLI Service'
Invoke-DaemonChange ${[mode, manifest, digest].map(quote).join(' ')} $root`;
  const encoded = Buffer.from(script, 'utf16le').toString('base64');
  const action = mode === 'install' ? 'Registrando e iniciando o serviço' : 'Removendo o serviço';
  const wrapper = `$ErrorActionPreference = 'Stop'
[Console]::OutputEncoding = [System.Text.UTF8Encoding]::new($false)
$start = [System.Diagnostics.ProcessStartInfo]::new()
$start.FileName = Join-Path $PSHOME 'powershell.exe'
$start.WorkingDirectory = [Environment]::SystemDirectory
$start.Arguments = '-NoProfile -NoLogo -NonInteractive -EncodedCommand ' + $env:DESKONNECT_SERVICE_COMMAND
$start.UseShellExecute = $true
$start.WindowStyle = 'Hidden'
$start.Verb = 'runas'
try { $process = [System.Diagnostics.Process]::Start($start) }
catch {
  $reason = $_.Exception
  while ($null -ne $reason) {
    if ($reason -is [System.ComponentModel.Win32Exception] -and $reason.NativeErrorCode -eq 1223) { exit 1223 }
    $reason = $reason.InnerException
  }
  throw
}
[Console]::WriteLine('${action}…')
$null = $process.Handle
$process.WaitForExit()
exit $process.ExitCode`;
  log.output('Aguardando autorização do Windows para alterar o serviço…');
  try {
    await launch(powershell, ['-NoProfile', '-NonInteractive', '-Command', wrapper],
      {...env, DESKONNECT_SERVICE_COMMAND: encoded}, system, log);
  } catch (error) {
    const message = {
      80: 'O diretório do serviço está bloqueado ou inacessível.',
      81: 'Serviço ou diretório pertencente a outra instalação. Se for MSI, remova-o com o instalador original.',
      82: 'O Windows não concluiu a remoção. Feche o aplicativo e repita a operação.',
      83: 'Falha ao verificar ou copiar os arquivos do build para Program Files.',
      84: 'Falha ao registrar ou iniciar o serviço. Consulte o log Sistema no Visualizador de Eventos.',
      85: 'Falha ao restaurar o serviço anterior. Verifique o serviço Deskonnect e repita a instalação.',
      86: 'Falha ao configurar a regra de entrada do Firewall do Windows para o servidor na sub-rede local (perfis Privado e Público).',
      1223: 'Autorização do Windows cancelada. O serviço não foi alterado.'
    }[error.exitCode];
    if (message) throw new Error(message, {cause: error});
    throw error;
  }
  const remove = mode === 'remove';
  log.output(remove ? 'Verificando a remoção do serviço…' : 'Verificando se o serviço está em execução…');
  await launch(powershell, ['-NoProfile', '-NonInteractive', '-Command', "$ErrorActionPreference = 'Stop'; " +
    (remove ? "if (Get-Service | Where-Object Name -eq 'Deskonnect') { throw 'Serviço ainda registrado.' }" :
      "(Get-Service -Name Deskonnect).WaitForStatus('Running', [TimeSpan]::FromSeconds(30))")], env, system, log);
  return remove ? 'Serviço Deskonnect removido ou já ausente.' : 'Serviço Deskonnect em execução.';
}

export function uninstallWindowsService(env, log, launch = command) {
  return manageWindowsService('remove', '', '', env, log, launch);
}

export async function installWindowsService(stage, work, env, log, launch = command) {
  const manifest = path.join(work, 'service-files.json');
  const data = JSON.stringify(await serviceFiles(stage));
  await writeFile(manifest, data, {flag: 'wx'});
  return manageWindowsService('install', manifest, createHash('sha256').update(data).digest('hex'), env, log, launch);
}

export async function installDeskonnect(log, {service = process.platform === 'win32'} = {}) {
  log.banner();
  log.next();
  if (Number(process.versions.node.split('.')[0]) < 22)
    throw new Error('O instalador requer Node.js 22 ou superior.');
  const os = process.platform;
  const manifest = await manifestFor(os, process.arch);
  if (os === 'linux' && !process.report.getReport().header.glibcVersionRuntime)
    throw new Error('O manifesto Linux requer glibc (GNU).');
  const destination = process.cwd();
  const archive = path.join(here, '..', 'source.tar.gz');
  const checkout = path.resolve(here, '../..');
  const packaged = existsSync(archive);
  if (!packaged && !existsSync(path.join(checkout, 'CMakePresets.json')))
    throw new Error('Fontes do Deskonnect indisponíveis.');
  log.next();
  let env = {...process.env, CMAKE_GENERATOR: 'Ninja'};
  if (os === 'win32') {
    env = await preparedSdkEnvironment(windowsBuildEnvironment(env, process.arch), process.arch, true);
    env.CC ||= 'cl';
    env.CXX ||= 'cl';
  }
  const missing = systemRequirements(os, env);
  const windowsToolsReady = os === 'win32' && missing.length === 0;
  const work = await mkdtemp(path.join(tmpdir(), 'deskonnect-install-'));
  try {
    if (missing.length === 0 || (atLeast(output('cmake', ['--version'], env), '3.24')
                                 && atLeast(output('ninja', ['--version'], env), '1.10'))) {
      await installTools(manifest, work, env, log);
      missing.push(...probeSdks(env, path.join(work, 'probe')).missing);
    } else {
      missing.push('A verificação do SDK Qt e do OpenSSL será concluída após corrigir os requisitos acima.');
    }
    if (missing.length) {
      const heading = windowsToolsReady ? 'MSVC e Windows SDK disponíveis. A preparação dos SDKs está incompleta:' :
        'Pré-requisitos para ' + os + '/' + process.arch + ':';
      throw new Error(heading + '\n- ' + missing.join('\n- ') +
        (os === 'win32' ? '\nExecute npx deskonnect prepare-windows e depois npx deskonnect install.' : ''));
    }
    await rustTools(manifest, work, env, log);
    log.next();
    const source = packaged ? path.join(work, 'source') : checkout;
    if (packaged) {
      await mkdir(source);
      await command('tar', ['-xzf', archive], env, source, log);
    }
    log.next();
    const build = path.join(work, 'build');
    const stage = path.join(work, 'app');
    const config = ['--preset', 'distribution', '-B', build];
    if (os === 'win32') config.push('-DBUILD_INSTALLER=OFF', '-DOPENSSL_ROOT_DIR=' + env.OPENSSL_ROOT_DIR);
    if (os === 'win32' && env.DESKONNECT_WINDOWS_AUDIO_PACKAGE_DIR)
      config.push('-DDESKONNECT_WINDOWS_AUDIO_PACKAGE_DIR=' + path.resolve(env.DESKONNECT_WINDOWS_AUDIO_PACKAGE_DIR));
    if (os === 'linux') {
      const include = path.join(here, 'probe', 'linux-x11.cmake');
      config.push('-DCMAKE_PROJECT_deskonnect_INCLUDE=' + include);
    }
    await command('cmake', config, env, source, log);
    await command('cmake', ['--build', build, '--config', 'Release', '--parallel', '8'], env, source, log);
    await command('cmake', ['--install', build, '--config', 'Release', '--prefix', stage], env, source, log);
    log.next();
    const bundle = os === 'darwin';
    const prefix = bundle ? path.join(stage, 'Deskonnect.app') : stage;
    const bin = path.join(prefix, bundle ? 'Contents/MacOS' : os === 'linux' ? 'bin' : '');
    const executables = ['deskonnect-desktop', 'deskonnect-core', bundle ? 'Deskonnect' : 'deskonnect'];
    if (os === 'win32') executables.push('deskonnect-daemon');
    for (const name of executables)
      await access(path.join(bin, name + (os === 'win32' ? '.exe' : '')));
    const target = await deliver(prefix, destination, bundle ? 'Deskonnect.app' : 'Deskonnect');
    if (!service) return target;
    log.next();
    log.output('Aplicativo instalado em ' + target + '. Aguardando autorização do Windows para registrar o serviço.');
    try {
      const status = await installWindowsService(stage, work, env, log);
      return 'Aplicativo: ' + target + '\n' + status;
    } catch (error) {
      throw new Error('Aplicativo instalado em ' + target + '. Etapa do daemon: ' + error.message);
    }
  } finally {
    await rm(work, {recursive: true, force: true});
  }
}
