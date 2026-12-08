// SPDX-License-Identifier: MIT
import { spawnSync } from 'node:child_process';
import { existsSync } from 'node:fs';
import path from 'node:path';

export function setupAudio(os, target, {run = spawnSync, exists = existsSync, root = process.getuid?.() === 0} = {}) {
  function execute(file, args, env = process.env) {
    const result = run(file, args, {stdio: 'inherit', env});
    if (result.error || result.status !== 0)
      throw new Error(result.error?.message || file + ' não concluiu a instalação.');
  }
  function privileged(file, args) {
    if (root) execute(file, args);
    else execute('/usr/bin/sudo', [file, ...args]);
  }
  if (os === 'darwin') {
    const pkg = path.join(target, 'Contents', 'Resources', 'Audio', 'DeskonnectAudio.pkg');
    if (!exists(pkg)) throw new Error('O aplicativo instalado não contém DeskonnectAudio.pkg.');
    privileged('/usr/sbin/installer', ['-pkg', pkg, '-target', '/']);
    return 'Componente de áudio instalado. Se o Core Audio ainda não o reconhecer, reinicie a sessão de áudio ou o Mac.';
  }
  if (os === 'win32') {
    const helper = path.win32.join(target, 'deskonnect-audio-endpoint.exe');
    for (const ext of ['inf', 'cat', 'sys']) {
      if (!exists(path.win32.join(target, 'Audio', 'DeskonnectAudio.' + ext)))
        throw new Error('O pacote do driver WaveRT assinado está indisponível para esta instalação.');
    }
    if (!exists(helper)) throw new Error('Componente de áudio ausente: ' + helper);
    const powershell = path.win32.join(process.env.SystemRoot || 'C:\\Windows', 'System32', 'WindowsPowerShell', 'v1.0', 'powershell.exe');
    execute(powershell, ['-NoProfile', '-NonInteractive', '-Command',
      "$ErrorActionPreference='Stop'; exit (Start-Process -FilePath $env:DESKONNECT_AUDIO_HELPER -ArgumentList 'install-driver' -Verb RunAs -Wait -PassThru).ExitCode"],
      {...process.env, DESKONNECT_AUDIO_HELPER: helper});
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
