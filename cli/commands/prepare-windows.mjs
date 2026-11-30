// SPDX-License-Identifier: MIT
import { prepareWindowsBuildTools } from '../install/install.mjs';

export const description = 'Prepara o MSVC e o Windows SDK.';

export function run(args) {
  if (args.length) throw new Error('Uso: deskonnect prepare-windows');
  if (process.platform !== 'win32') throw new Error('Este comando está disponível somente no Windows.');
  prepareWindowsBuildTools(process.env, process.arch);
  console.log('MSVC e Windows SDK disponíveis. Execute deskonnect install.');
}
