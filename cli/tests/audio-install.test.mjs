// SPDX-License-Identifier: MIT
import test from 'node:test';
import assert from 'node:assert/strict';
import {setupAudio} from '../install/audio.mjs';

test('macOS passes the complete package path as one sudo argument', () => {
  let call;
  setupAudio('darwin', '/Some Path/Deskonnect.app', {root: false, exists: () => true,
    run(file, args) { call = [file, ...args]; return {status: 0}; }});
  assert.deepEqual(call, ['/usr/bin/sudo', '/usr/sbin/installer', '-pkg',
    '/Some Path/Deskonnect.app/Contents/Resources/Audio/DeskonnectAudio.pkg', '-target', '/']);
});

test('Windows checks all signed package components before asking for elevation', () => {
  assert.throws(() => setupAudio('win32', 'C:\\App', {exists: file => !file.endsWith('.cat'),
    run: assert.fail}), /WaveRT/);
  let helper;
  setupAudio('win32', 'C:\\Some Path', {exists: () => true, run(file, args, opts) {
    assert.match(args.at(-1), /-Verb RunAs/);
    helper = opts.env.DESKONNECT_AUDIO_HELPER;
    return {status: 0};
  }});
  assert.equal(helper, 'C:\\Some Path\\deskonnect-audio-endpoint.exe');
});

test('Linux installs missing packages then verifies the user session; repeat skips installation', () => {
  let installed = false, count = 0;
  const deps = {root: false, exists: f => f.endsWith('/apt-get'), run(f, args) {
    if (f === '/usr/bin/sudo') {
      assert.deepEqual(args, ['/usr/bin/apt-get', 'install', 'pipewire', 'pipewire-bin', 'wireplumber']);
      installed = true;
      count++;
    }
    return {status: installed ? 0 : 1};
  }};
  setupAudio('linux', '/app', deps);
  setupAudio('linux', '/app', deps);
  assert.equal(count, 1);
  assert.throws(() => setupAudio('linux', '/app', {run: (f, args) => ({status: args.length ? 0 : 1})}), /sessão/);
});
