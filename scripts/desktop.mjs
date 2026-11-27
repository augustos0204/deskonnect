// SPDX-License-Identifier: MIT
import { spawnSync } from 'node:child_process';
import { existsSync } from 'node:fs';
import path from 'node:path';

const build = path.resolve('build/desktop');
const prefix = path.join(build, 'npm');
const mac = process.platform === 'darwin';
const executable = path.join(prefix, mac ? 'Deskonnect.app' :
  process.platform === 'win32' ? 'deskonnect-desktop.exe' : 'bin/deskonnect-desktop');

function run(program, args) {
  const result = spawnSync(program, args, { stdio: 'inherit' });
  if (result.error) console.error(result.error.message);
  process.exitCode = result.status ?? 1;
}

if (process.argv[2] === 'install') {
  run('cmake', ['--install', build, '--config', 'Release', '--prefix', prefix]);
} else if (process.argv[2] === 'start' && existsSync(executable)) {
  run(mac ? 'open' : executable, mac ? [executable] : []);
} else {
  console.error('Execute npm run build antes de npm start.');
  process.exitCode = 1;
}
