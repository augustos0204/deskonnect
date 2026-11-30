// SPDX-License-Identifier: MIT
import { installDeskonnect } from '../install/install.mjs';
import { setupLogger } from '../install/setup-ui.mjs';

export const description = 'Compila e instala o Deskonnect na pasta atual.';

export async function run(args) {
  if (args.length) throw new Error('Uso: deskonnect install');
  const log = setupLogger();
  try {
    log.success(await installDeskonnect(log));
    return 0;
  } catch (error) {
    log.fail(error);
    return 1;
  }
}
