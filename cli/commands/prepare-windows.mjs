// SPDX-License-Identifier: MIT
import { prepareWindowsBuildTools, uninstallWindowsBuildTools } from '../install/install.mjs';
import { setupLogger } from '../install/setup-ui.mjs';

export const description = 'Prepara o MSVC e o Windows SDK. Use --uninstall para remover os Build Tools 2022.';

export async function run(args) {
  const remove = args.length === 1 && args[0] === '--uninstall';
  if (args.length && !remove) throw new Error('Uso: deskonnect prepare-windows [--uninstall]');
  if (process.platform !== 'win32') throw new Error('Este comando está disponível somente no Windows.');
  const log = setupLogger(process.stderr, process.env, remove ? {
    heading: 'Remoção dos Build Tools', stages: ['Localizando Build Tools 2022', 'Desinstalando com WinGet'],
    done: ['Consulta concluída', 'Build Tools removidos'], successTitle: 'Remoção concluída', errorTitle: 'Erro de remoção',
  } : {
    heading: 'Preparação do Windows', stages: ['Verificando MSVC e Windows SDK', 'Preparando ferramentas', 'Validando o ambiente'],
    done: ['Ambiente verificado', 'Ferramentas disponíveis', 'Ambiente validado'],
    successTitle: 'Preparação concluída', errorTitle: 'Erro de preparação',
  });
  log.banner();
  log.next();
  try {
    if (remove) {
      await uninstallWindowsBuildTools(process.env, log);
      log.success('Build Tools 2022 removidos. Para reinstalar: npx deskonnect prepare-windows');
    } else {
      await prepareWindowsBuildTools(process.env, process.arch, undefined, undefined, log);
      log.success('MSVC e Windows SDK disponíveis.\nO build também requer Qt e OpenSSL. Execute npx deskonnect install.');
    }
    return 0;
  } catch (error) {
    log.fail(error);
    return 1;
  }
}
