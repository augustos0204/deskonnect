// SPDX-License-Identifier: MIT
import { execFileSync } from 'node:child_process';
import { cpSync, mkdirSync, mkdtempSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import path from 'node:path';

const here = import.meta.dirname;
const root = path.resolve(here, '../..');
const [option, directory] = process.argv.slice(2);
if (option !== undefined && (option !== '--stage' || !directory || process.argv.length !== 4))
  throw new Error('Uso: node pack.mjs [--stage diretório-novo]');
const stage = directory ? path.resolve(directory) : mkdtempSync(path.join(tmpdir(), 'deskonnect-pack-'));
if (directory) mkdirSync(stage);
try {
  for (const file of ['package.json', 'README.md'])
    cpSync(path.join(here, file), path.join(stage, file));
  mkdirSync(path.join(stage, 'cli'));
  for (const file of ['cli.mjs', 'commands', 'install'])
    cpSync(path.join(root, 'cli', file), path.join(stage, 'cli', file), {recursive: true});
  for (const file of ['LICENSE', 'LICENSES'])
    cpSync(path.join(root, file), path.join(stage, file), { recursive: true });
  // Follow the source icon aliases while packing so Windows can extract without symlink privileges.
  execFileSync('tar', ['-czhf', path.join(stage, 'cli/source.tar.gz'), '--exclude=.DS_Store',
    'CMakeLists.txt', 'CMakePresets.json', 'cmake', 'deploy', 'docs', 'src',
    'translations', 'LICENSE', 'LICENSES', 'tauri-ui/CMakeLists.txt', 'tauri-ui/native', 'tauri-ui/web',
    'tauri-ui/src-tauri/Cargo.toml', 'tauri-ui/src-tauri/Cargo.lock', 'tauri-ui/src-tauri/build.rs',
    'tauri-ui/src-tauri/src', 'tauri-ui/src-tauri/tauri.conf.json', 'tauri-ui/src-tauri/capabilities',
    'tauri-ui/src-tauri/icons'], { cwd: root, stdio: 'inherit' });
  if (!directory) {
    const options = {cwd: stage, stdio: 'inherit', env: {...process.env, npm_config_pack_destination: process.cwd()}};
    if (process.platform === 'win32')
      execFileSync('cmd.exe', ['/d', '/c', 'npm pack'], options);
    else
      execFileSync('npm', ['pack'], options);
  }
} finally {
  if (!directory) rmSync(stage, {recursive: true, force: true});
}
