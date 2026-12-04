// SPDX-License-Identifier: MIT
import {execFileSync} from 'node:child_process';
import {constants} from 'node:fs';
import {access, stat} from 'node:fs/promises';
import path from 'node:path';

export const description = 'Verifica os arquivos e executáveis da instalação local.';

export async function run(args) {
  if (args.length) throw new Error('Uso: deskonnect verify (na pasta usada para instalar)');
  const mac = process.platform === 'darwin';
  const windows = process.platform === 'win32';
  const bundle = path.resolve(mac ? 'Deskonnect.app' : 'Deskonnect');
  const bin = path.join(bundle, mac ? 'Contents/MacOS' : windows ? '' : 'bin');
  const suffix = windows ? '.exe' : '';
  const desktop = path.join(bin, 'deskonnect-desktop' + suffix);
  const session = windows ? 'deskonnect-session.dll' : mac ? 'libdeskonnect-session.dylib' : 'libdeskonnect-session.so';
  for (const file of [desktop, path.join(bin, session)]) {
    if (!(await stat(file)).isFile()) throw new Error('Arquivo de instalação inválido: ' + file);
    await access(file, file === desktop ? constants.X_OK : constants.R_OK);
  }
  const launcher = path.join(bin, mac ? 'Deskonnect' : 'deskonnect' + suffix);
  const core = path.join(bin, 'deskonnect-core' + suffix);
  const options = {encoding: 'utf8', timeout: 10000, windowsHide: true};
  for (const [program, expected] of [[launcher, /Deskonnect\s+\d/i], [core, /deskonnect-core\s+v\d/i]]) {
    const output = execFileSync(program, ['--version'], options).trim();
    if (!expected.test(output)) throw new Error('Resposta de versão inesperada de ' + program + ': ' + output);
    console.log(output.split(/\r?\n/)[0]);
  }
  if (mac) execFileSync('codesign', ['--verify', '--deep', '--strict', bundle], options);
  console.log('Instalação local verificada em ' + bundle);
}
