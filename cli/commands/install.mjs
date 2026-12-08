// SPDX-License-Identifier: MIT
import { installDeskonnect } from '../install/install.mjs';
import path from 'node:path';
import { createInterface } from 'node:readline';
import { setupAudio } from '../install/audio.mjs';
import { setupLogger } from '../install/setup-ui.mjs';

export const description = 'Compila e instala o Deskonnect. Oferece o setup opcional de áudio. Use --audio para selecioná-lo diretamente. No Windows, --no-service instala só o aplicativo.';

async function askAboutAudio() {
  const lines = createInterface({input: process.stdin, terminal: false});
  const prompt = 'Preparar microfone e alto-falante virtuais? [s/N] ';
  try {
    process.stderr.write(prompt);
    for await (const line of lines) {
      const answer = line.trim().toLowerCase();
      if (['s', 'sim'].includes(answer)) return true;
      if (['', 'n', 'não', 'nao'].includes(answer)) return false;
      process.stderr.write('Responda sim ou não. ' + prompt);
    }
    return false;
  } finally {
    lines.close();
  }
}

export async function run(args) {
  const flags = new Set(args);
  if (flags.size !== args.length || args.some(arg => !['--audio', '--service', '--no-service'].includes(arg))
      || (flags.has('--service') && flags.has('--no-service')))
    throw new Error('Uso: deskonnect install [--audio] [--no-service | --service]');
  if (process.platform !== 'win32' && (flags.has('--service') || flags.has('--no-service')))
    throw new Error('A opção de serviço requer Windows.');
  const service = process.platform === 'win32' && !flags.has('--no-service');
  const log = setupLogger(process.stderr, process.env, service ? {heading: 'Instalação com serviço', service: true} : {});
  try {
    log.success(await installDeskonnect(log, {service}));
  } catch (error) {
    log.fail(error);
    return 1;
  }
  const interactive = process.stdin.isTTY && process.stderr.isTTY && !process.env.CI;
  if (flags.has('--audio') || (interactive && await askAboutAudio())) {
    try {
      const target = path.resolve(process.platform === 'darwin' ? 'Deskonnect.app' : 'Deskonnect');
      console.error(setupAudio(process.platform, target));
    } catch (error) {
      console.error('Aplicativo instalado. Setup de áudio pendente. ' + error.message);
      return 1;
    }
  } else {
    console.error('Para preparar também o áudio virtual, use deskonnect install --audio.');
  }
  return 0;
}
