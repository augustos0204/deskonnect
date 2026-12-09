// SPDX-License-Identifier: MIT
import test from 'node:test';
import assert from 'node:assert/strict';
import {createHash} from 'node:crypto';
import {mkdtemp, readFile, readdir, rm} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import path from 'node:path';
import {setupAudio, obtainWindowsDriver} from '../install/audio.mjs';

test('macOS passes the complete package path as one sudo argument', async () => {
  let call;
  await setupAudio('darwin', '/Some Path/Deskonnect.app', {root: false, exists: () => true,
    run(file, args) { call = [file, ...args]; return {status: 0}; }});
  assert.deepEqual(call, ['/usr/bin/sudo', '/usr/sbin/installer', '-pkg',
    '/Some Path/Deskonnect.app/Contents/Resources/Audio/DeskonnectAudio.pkg', '-target', '/']);
});

test('Windows checks all signed package components before asking for elevation', async () => {
  await assert.rejects(setupAudio('win32', 'C:\\App', {exists: file => !file.endsWith('.cat'),
    run: () => ({status: 1}), windowsCommand: assert.fail}), /WaveRT/);
  let helper;
  await setupAudio('win32', 'C:\\Some Path', {exists: () => true, run: () => ({status: 1}), windowsCommand(file, args, env) {
    assert.match(args.at(-1), /-Verb RunAs/);
    helper = env.DESKONNECT_AUDIO_HELPER;
    return {status: 0};
  }});
  assert.equal(helper, 'C:\\Some Path\\deskonnect-audio-endpoint.exe');
});

test('Linux installs missing packages then verifies the user session; repeat skips installation', async () => {
  let installed = false, count = 0;
  const deps = {root: false, exists: f => f.endsWith('/apt-get'), run(f, args) {
    if (f === '/usr/bin/sudo') {
      assert.deepEqual(args, ['/usr/bin/apt-get', 'install', 'pipewire', 'pipewire-bin', 'wireplumber']);
      installed = true;
      count++;
    }
    return {status: installed ? 0 : 1};
  }};
  await setupAudio('linux', '/app', deps);
  await setupAudio('linux', '/app', deps);
  assert.equal(count, 1);
  await assert.rejects(setupAudio('linux', '/app', {run: (f, args) => ({status: args.length ? 0 : 1})}), /sessão/);
});

test('Windows reuses an active driver without elevation or package files', async () => {
  const result = await setupAudio('win32', 'C:\\App', {
    exists: file => file.endsWith('.exe'),
    run(file, args) { assert.deepEqual(args, ['driver-status']); return {status: 0}; },
    windowsCommand: assert.fail
  });
  assert.match(result, /já disponível/);
});

test('driver download exposes the complete package only after all hashes match', async t => {
  const target = await mkdtemp(path.join(tmpdir(), 'driver-'));
  t.after(() => rm(target, {recursive: true, force: true}));
  const assets = ['inf', 'sys', 'cat'].map(ext => ({url: 'https://example.org/DeskonnectAudio.' + ext,
    sha256: createHash('sha256').update(ext).digest('hex')}));
  const fetchAsset = async url => new Response(url.pathname.split('.').at(-1));
  await assert.rejects(obtainWindowsDriver(target, assets, undefined, async () => new Response('invalid')), /SHA-256/);
  assert.deepEqual(await readdir(target), []);
  await obtainWindowsDriver(target, assets, undefined, fetchAsset);
  for (const ext of ['inf', 'sys', 'cat'])
    assert.equal(await readFile(path.join(target, 'Audio', 'DeskonnectAudio.' + ext), 'utf8'), ext);
});
