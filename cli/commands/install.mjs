// SPDX-License-Identifier: MIT
import { installDeskonnect, uninstallWindowsService } from '../install/install.mjs';
import { setupLogger } from '../install/setup-ui.mjs';

export const description = 'Compila e instala o Deskonnect. No Windows, --uninstall remove o serviço e --no-service instala só o aplicativo.';

export async function run(args) {
  const [flag] = args;
  if (args.length && (args.length !== 1 || !['--service', '--no-service', '--uninstall'].includes(flag)))
    throw new Error('Uso: deskonnect install [--no-service | --service | --uninstall]');
  if (flag && process.platform !== 'win32') throw new Error(flag + ' requer Windows.');
  const remove = flag === '--uninstall';
  const service = process.platform === 'win32' && flag !== '--no-service';
  const task = remove ? {heading: 'Remoção do serviço', stages: ['Removendo o daemon'], done: ['Serviço removido'],
    successTitle: 'Remoção do serviço', errorTitle: 'Erro de remoção'} :
    service ? {heading: 'Instalação com serviço', service: true} : {};
  const log = setupLogger(process.stderr, process.env, task);
  try {
    if (remove) {
      log.banner();
      log.next();
      log.success(await uninstallWindowsService(process.env, log));
    } else {
      log.success(await installDeskonnect(log, {service}));
    }
    return 0;
  } catch (error) {
    log.fail(error);
    return 1;
  }
}
