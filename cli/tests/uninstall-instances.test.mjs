// SPDX-License-Identifier: MIT
import test from 'node:test';
import assert from 'node:assert/strict';
import {spawn} from 'node:child_process';
import {once} from 'node:events';
import {copyFile, mkdir, mkdtemp, readFile, rm, symlink, writeFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import path from 'node:path';
import {fileURLToPath} from 'node:url';

test('CLI uninstall stops only the owned image among two running installations', async () => {
  const root = await mkdtemp(path.join(tmpdir(), 'Deskonnect instances '));
  const windows = process.platform === 'win32';
  const mac = process.platform === 'darwin';
  const packageName = mac ? 'Deskonnect.app' : 'Deskonnect';
  const receipt = '.deskonnect-npm-install.json';
  const children = [];
  const cli = fileURLToPath(new URL('../cli.mjs', import.meta.url));
  async function install(folder) {
    const cwd = path.join(root, folder);
    const target = path.join(cwd, packageName);
    const bin = path.join(target, mac ? 'Contents/MacOS' : windows ? '' : 'bin');
    await mkdir(bin, {recursive:true});
    await writeFile(path.join(cwd, receipt), JSON.stringify({name:packageName}));
    const executable = path.join(bin, 'deskonnect-desktop' + (windows ? '.exe' : ''));
    await copyFile(process.execPath, executable);
    const child = spawn(executable, ['-e', "process.send('ready'); setInterval(() => {}, 60_000)"],
      {stdio: ['ignore', 'ignore', 'inherit', 'ipc']});
    children.push(child);
    await once(child, 'message', {signal: AbortSignal.timeout(5000)});
    return {cwd, bin, executable, child};
  }
  try {
    const a = await install('build');
    const b = await install('build backup');
    if (!windows) await symlink(b.executable, path.join(a.bin, 'deskonnect-core'));
    const uninstall = spawn(process.execPath, [cli, 'uninstall'], {cwd:a.cwd, stdio:['ignore','ignore','pipe']});
    let diagnostic = '';
    uninstall.stderr.on('data', chunk => { diagnostic += chunk; });
    const [status] = await once(uninstall, 'exit');
    assert.equal(status, 0, diagnostic);
    assert.ok(a.child.exitCode !== null || a.child.signalCode !== null, 'process in removed build survived');
    assert.equal(b.child.exitCode, null, 'process in the other build exited');
    assert.equal(b.child.signalCode, null, 'process in the other build was killed');
    process.kill(b.child.pid, 0);
    await assert.rejects(readFile(path.join(a.cwd, receipt)), {code:'ENOENT'});
    assert.equal(await readFile(path.join(b.cwd, receipt), 'utf8'), JSON.stringify({name:packageName}));
  } finally {
    for (const child of children) {
      if (child.pid && child.exitCode === null && child.signalCode === null) {
        const exit = once(child, 'exit');
        child.kill();
        await exit;
      }
    }
    await rm(root, {recursive:true, force:true});
  }
});
