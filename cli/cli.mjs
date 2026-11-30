#!/usr/bin/env node
// SPDX-License-Identifier: MIT
import { readdir } from 'node:fs/promises';

const directory = new URL('./commands/', import.meta.url);

async function loadCommand(name) {
  const {description, run} = await import(new URL(name + '.mjs', directory));
  if (typeof description !== 'string' || typeof run !== 'function') {
    throw new Error('Comando inválido: ' + name);
  }
  return {description, run};
}

async function main([name, ...args]) {
  const entries = await readdir(directory, {withFileTypes: true});
  const names = entries.filter(entry => entry.isFile() && /^[a-z][a-z0-9-]*\.mjs$/.test(entry.name))
    .map(entry => entry.name.slice(0, -4)).sort();

  if (names.includes(name)) {
    const command = await loadCommand(name);
    return command.run(args);
  }
  const help = !args.length && [undefined, '--help', '-h'].includes(name);
  if (!help) console.error('Comando desconhecido: ' + name);
  console.log('Uso: deskonnect <comando>\n\nComandos disponíveis:');
  for (const command of names)
    console.log('  ' + command + '  ' + (await loadCommand(command)).description);
  return help ? 0 : 1;
}

try {
  process.exitCode = (await main(process.argv.slice(2))) ?? 0;
} catch (error) {
  console.error('Deskonnect: ' + error.message);
  process.exitCode = 1;
}
