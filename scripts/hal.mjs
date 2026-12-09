// SPDX-License-Identifier: MIT
import {execFileSync} from 'node:child_process';
import {existsSync} from 'node:fs';
import {fileURLToPath} from 'node:url';

const driver = '/Library/Audio/Plug-Ins/HAL/DeskonnectAudio.driver';
const receipt = 'com.deskonnect.audio.hal';
const pkg = fileURLToPath(new URL('../build/desktop/tauri-ui/native/audio/DeskonnectAudio.pkg', import.meta.url));

function runAsAdmin(file, args) {
  if (process.getuid() === 0) execFileSync(file, args, {stdio: 'inherit'});
  else execFileSync('/usr/bin/sudo', [file, ...args], {stdio: 'inherit'});
}

function main(action) {
  if (!['install', 'uninstall'].includes(action)) throw new Error('Use hal:install ou hal:uninstall.');
  if (process.platform !== 'darwin') {
    console.log('O HAL do Deskonnect é exclusivo do macOS.');
    return;
  }
  if (action === 'install') {
    if (!existsSync(pkg)) throw new Error('Pacote HAL ausente. Execute npm run configure e depois cmake --build build/desktop --config Release --target deskonnect-audio-package.');
    console.log('A instalação recarrega o Core Audio e interrompe brevemente o som do Mac.');
    runAsAdmin('/usr/sbin/installer', ['-pkg', pkg, '-target', '/']);
    console.log('HAL do Deskonnect instalado.');
    return;
  }

  const receipts = execFileSync('/usr/sbin/pkgutil', ['--pkgs'], {encoding: 'utf8'});
  const registered = receipts.split(/\r?\n/).includes(receipt);
  const installed = existsSync(driver);
  if (installed) runAsAdmin('/bin/rm', ['-r', driver]);
  if (registered) runAsAdmin('/usr/sbin/pkgutil', ['--forget', receipt]);
  console.log(installed || registered ? 'HAL do Deskonnect removido.' : 'O HAL do Deskonnect já está ausente.');
}

try {
  main(process.argv[2]);
} catch (error) {
  console.error(error.message);
  process.exitCode = 1;
}
