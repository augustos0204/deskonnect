// SPDX-License-Identifier: MIT
import { prepareWindowsBuildTools, prepareWindowsSdks, windowsBuildEnvironment, uninstallWindowsBuildTools } from '../install/install.mjs';
import { setupLogger } from '../install/setup-ui.mjs';

export const description = 'Prepara MSVC, Windows SDK, Qt e OpenSSL. Use --uninstall para remover os Build Tools 2022.';

export async function run(args) {
  const remove = args.length === 1 && args[0] === '--uninstall';
  if (args.length && !remove) throw new Error('Uso: deskonnect prepare-windows [--uninstall]');
  if (process.platform !== 'win32') throw new Error('Este comando está disponível somente no Windows.');
  const log = setupLogger(process.stderr, process.env, remove ? {
    heading: 'Remoção dos Build Tools', stages: ['Localizando Build Tools 2022', 'Desinstalando com WinGet'],
    done: ['Consulta concluída', 'Build Tools removidos'], successTitle: 'Remoção concluída', errorTitle: 'Erro de remoção',
  } : {
    heading: 'Preparação do Windows', stages: ['Preparando MSVC e Windows SDK', 'Verificando os kits instalados', 'Preparando Qt', 'Preparando OpenSSL', 'Validando os SDKs com CMake'],
    done: ['Build Tools disponíveis', 'Kits verificados', 'Qt preparado', 'OpenSSL preparado', 'SDKs validados'],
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
      log.next();
      await prepareWindowsSdks(windowsBuildEnvironment(process.env, process.arch), process.arch, log);
      log.success('MSVC, Windows SDK, Qt e OpenSSL disponíveis. Execute npx deskonnect install.');
    }
    return 0;
  } catch (error) {
    log.fail(error);
    return 1;
  }
}
