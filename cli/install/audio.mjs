// SPDX-License-Identifier: MIT
import { spawnSync } from 'node:child_process';
import { existsSync } from 'node:fs';
import path from 'node:path';
import {mkdtemp, rename, rm} from 'node:fs/promises';
import {command, downloadArchives, manifestFor} from './install.mjs';

const driverFiles = ['DeskonnectAudio.inf', 'DeskonnectAudio.sys', 'DeskonnectAudio.cat'];

export async function obtainWindowsDriver(target, assets, log, fetchAsset = fetch) {
  if (!Array.isArray(assets) || assets.length !== driverFiles.length ||
      !driverFiles.every(file => assets.some(asset => path.posix.basename(new URL(asset.url).pathname) === file)))
    throw new Error('Pacote WaveRT assinado sem download cadastrado para esta arquitetura. ' +
      'Para um build local com o pacote assinado, defina DESKONNECT_WINDOWS_AUDIO_PACKAGE_DIR antes de instalar.');
  const folder = path.join(target, 'Audio');
  const staging = await mkdtemp(path.join(target, '.audio-'));
  try {
    await downloadArchives(assets, staging, log, fetchAsset);
    await rename(staging, folder);
  } finally {
    await rm(staging, {recursive: true, force: true});
  }
}


export async function setupAudio(os, target, {run = spawnSync, exists = existsSync, root = process.getuid?.() === 0,
  log, windowsCommand = command} = {}) {
  function execute(file, args, env = process.env) {
    const result = run(file, args, {stdio: 'inherit', env});
    if (result.error || result.status !== 0)
      throw new Error(result.error?.message || file + ' não concluiu a instalação.');
  }
  function privileged(file, args) {
    const action = () => root ? execute(file, args) : execute('/usr/bin/sudo', [file, ...args]);
    if (log?.interactive) log.withNativeTerminal(action);
    else action();
  }
  if (os === 'darwin') {
    const pkg = path.join(target, 'Contents', 'Resources', 'Audio', 'DeskonnectAudio.pkg');
    if (!exists(pkg)) throw new Error('O aplicativo instalado não contém DeskonnectAudio.pkg.');
    log?.output('A instalação recarrega o Core Audio e interrompe brevemente o som do Mac.');
    privileged('/usr/sbin/installer', ['-pkg', pkg, '-target', '/']);
    return 'Componente de áudio instalado. Confira a disponibilidade no diálogo de áudio do Deskonnect.';
  }
  if (os === 'win32') {
    const helper = path.win32.join(target, 'deskonnect-audio-endpoint.exe');
    if (!exists(helper)) throw new Error('Componente de áudio ausente: ' + helper);
    if (run(helper, ['driver-status'], {stdio: 'ignore', timeout: 5000}).status === 0)
      return 'Driver de áudio já disponível.';
    if (!driverFiles.every(file => exists(path.win32.join(target, 'Audio', file)))) {
      const manifest = await manifestFor(os, process.arch);
      await obtainWindowsDriver(target, manifest.audioDriver, log);
    }
    log?.output('Aguardando autorização do Windows para instalar o driver.');
    const powershell = path.win32.join(process.env.SystemRoot || 'C:\\Windows', 'System32', 'WindowsPowerShell', 'v1.0', 'powershell.exe');
    await windowsCommand(powershell, ['-NoProfile', '-NonInteractive', '-Command',
      "$ErrorActionPreference='Stop'; exit (Start-Process -FilePath $env:DESKONNECT_AUDIO_HELPER -ArgumentList 'install-driver' -Verb RunAs -Wait -PassThru).ExitCode"],
      {...process.env, DESKONNECT_AUDIO_HELPER: helper}, target, log);
    return 'Driver de áudio instalado.';
  }
  const has = (name, args) => run(name, args, {stdio: 'ignore', timeout: 5000}).status === 0;
  const toolsReady = () => has('pw-cat', ['--version']) && has('pw-dump', ['--version']);
  const sessionReady = () => has('pw-dump', []);
  const managed = has('wireplumber', ['--version']) || has('pipewire-media-session', ['--version']);
  if (!toolsReady() || !managed) {
    const managers = [
      ['/usr/bin/apt-get', ['install', 'pipewire', 'pipewire-bin']],
      ['/usr/bin/dnf', ['install', 'pipewire', 'pipewire-utils']],
      ['/usr/bin/pacman', ['-S', '--needed', 'pipewire', 'pipewire-audio']],
    ];
    const selected = managers.find(([file]) => exists(file));
    if (!selected) throw new Error('Instale PipeWire, pw-cat, pw-dump e um gerenciador de sessão pela sua distribuição.');
    const [file, args] = selected;
    privileged(file, managed ? args : [...args, 'wireplumber']);
  }
  if (!toolsReady() || !sessionReady())
    throw new Error('Confira o serviço PipeWire e seu gerenciador na sessão de desktop do usuário. Execute pw-dump nessa sessão.');
  return 'Ferramentas de áudio disponíveis e sessão PipeWire acessível.';
}
