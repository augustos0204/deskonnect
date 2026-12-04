// SPDX-License-Identifier: MIT
import { installDeskonnect } from '../install/install.mjs';
import { setupLogger } from '../install/setup-ui.mjs';

export const description = 'Compila e instala o Deskonnect. No Windows, --no-service instala só o aplicativo.';

export async function run(args) {
  const [flag] = args;
  if (args.length && (args.length !== 1 || !['--service', '--no-service'].includes(flag)))
    throw new Error('Uso: deskonnect install [--no-service | --service]');
  if (flag && process.platform !== 'win32') throw new Error(flag + ' requer Windows.');
  const service = process.platform === 'win32' && flag !== '--no-service';
  const log = setupLogger(process.stderr, process.env, service ? {heading: 'Instalação com serviço', service: true} : {});
  try {
    log.success(await installDeskonnect(log, {service}));
    return 0;
  } catch (error) {
    log.fail(error);
    return 1;
  }
}
