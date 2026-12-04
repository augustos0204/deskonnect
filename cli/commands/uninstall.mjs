// SPDX-License-Identifier: MIT
import {removeInstallation, uninstallWindowsService} from '../install/install.mjs';
import {setupLogger} from '../install/setup-ui.mjs';

export const description = 'Remove o aplicativo instalado nesta pasta e encerra seus executáveis. No Windows, use --service para remover o serviço compartilhado.';

export async function run(args) {
  const [flag] = args;
  if (args.length && (args.length !== 1 || !['--service', '--no-service'].includes(flag)))
    throw new Error('Uso: deskonnect uninstall' + (process.platform === 'win32' ? ' [--service | --no-service]' : ''));
  if (flag && process.platform !== 'win32') throw new Error(flag + ' requer Windows.');
  const serviceOnly = flag === '--service';
  const log = setupLogger(process.stderr, process.env, {
    heading: serviceOnly ? 'Remoção do serviço' : 'Desinstalação local',
    stages: [serviceOnly ? 'Removendo o daemon' : 'Removendo a instalação'], done: ['Verificação concluída'],
    successTitle: 'Desinstalação concluída', errorTitle: 'Erro de desinstalação'
  });
  log.banner();
  log.next();
  try {
    const removeService = () => uninstallWindowsService(process.env, log);
    if (serviceOnly) {
      log.success(await removeService());
    } else {
      log.success(await removeInstallation(process.cwd()));
    }
    return 0;
  } catch (error) {
    log.fail(error);
    return 1;
  }
}
