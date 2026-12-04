// SPDX-License-Identifier: MIT
import {execFileSync} from 'node:child_process';
import {lstat, readdir, readlink, realpath} from 'node:fs/promises';
import path from 'node:path';
import {setTimeout as delay} from 'node:timers/promises';

const windowsStop = `
$ErrorActionPreference = 'Stop'
$paths = ConvertFrom-Json -InputObject $env:DESKONNECT_LOCAL_IMAGES
$names = @($paths | ForEach-Object { [IO.Path]::GetFileNameWithoutExtension($_) })
foreach ($p in (Get-Process -Name $names -ErrorAction SilentlyContinue)) {
  try {
    # Hold the process object open while checking its image and terminating it.
    try { $null = $p.Handle; $image = $p.MainModule.FileName } catch { continue }
    if ($paths -cnotcontains $image) { continue }
    if ($p.CloseMainWindow() -and $p.WaitForExit(2000)) { continue }
    if (!$p.HasExited) { $p.Kill() }
    if (!$p.WaitForExit(5000)) { throw "Não foi possível encerrar $image" }
  } finally { $p.Dispose() }
}`;

async function posixProcesses(paths, stop) {
  if (process.platform === 'darwin') {
    const pids = execFileSync('/bin/ps', ['-axo', 'pid='], {encoding:'utf8'}).trim().split(/\s+/);
    const script = path.join(import.meta.dirname, 'stop-local-mac.js');
    return JSON.parse(execFileSync('/usr/bin/osascript', ['-l', 'JavaScript', script, stop ? 'stop' : 'check',
      JSON.stringify(paths), ...pids], {encoding:'utf8'}));
  }
  const found = [];
  for (const entry of await readdir('/proc')) {
    if (!/^\d+$/.test(entry)) continue;
    const pid = Number(entry);
    try {
      if (!paths.includes(await readlink('/proc/' + entry + '/exe'))) continue;
      if (stop) process.kill(pid, 'SIGTERM');
      found.push(pid);
    } catch (error) {
      if (!['ENOENT', 'ESRCH', 'EACCES'].includes(error.code)) throw error;
    }
  }
  return found;
}

export async function stopLocalProcesses(target) {
  const platform = process.platform;
  const directory = await realpath(path.dirname(target));
  const root = path.join(directory, path.basename(target));
  const bin = platform === 'darwin' ? path.join(root, 'Contents', 'MacOS') :
    platform === 'linux' ? path.join(root, 'bin') : root;
  const names = ['deskonnect-desktop', platform === 'darwin' ? 'Deskonnect' : 'deskonnect', 'deskonnect-core'];
  if (platform === 'win32') names.push('deskonnect-daemon');
  const paths = [];
  for (const name of names) {
    const file = path.join(bin, name + (platform === 'win32' ? '.exe' : ''));
    try {
      // A symlink or junction into a sibling installation does not confer ownership.
      if ((await lstat(file)).isFile() && (await realpath(file)) === file) paths.push(file);
    } catch (error) {
      if (error.code !== 'ENOENT' && error.code !== 'ENOTDIR') throw error;
    }
  }
  if (!paths.length) return;
  if (platform === 'win32') {
    const powershell = path.join(process.env.SystemRoot, 'System32/WindowsPowerShell/v1.0/powershell.exe');
    execFileSync(powershell, ['-NoProfile', '-NonInteractive', '-Command', windowsStop],
      {env:{...process.env, DESKONNECT_LOCAL_IMAGES:JSON.stringify(paths)}, windowsHide:true});
    return;
  }
  const deadline = Date.now() + 5000;
  let remaining = await posixProcesses(paths, true);
  while (remaining.length && Date.now() < deadline) {
    await delay(100);
    remaining = await posixProcesses(paths, false);
  }
  if (remaining.length) throw new Error('Feche o Deskonnect desta instalação e tente novamente: ' + root);
}
