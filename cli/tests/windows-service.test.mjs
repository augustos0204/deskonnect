// SPDX-License-Identifier: MIT
import assert from 'node:assert/strict';
import test from 'node:test';
import {spawnSync} from 'node:child_process';
import {mkdtemp, mkdir, readFile, rm, writeFile, access} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import path from 'node:path';
import {installWindowsService, uninstallWindowsService} from '../install/install.mjs';

async function fixture(t) {
  const root = await mkdtemp(path.join(tmpdir(), "service test '"));
  t.after(() => rm(root, {recursive: true, force: true}));
  const stage = path.join(root, 'stage');
  await mkdir(path.join(stage, 'plugins'), {recursive: true});
  for (const name of ['deskonnect-daemon.exe', 'deskonnect-core.exe', 'deskonnect-desktop.exe', 'plugins/qt.dll'])
    await writeFile(path.join(stage, name), 'first build');
  return {root, stage};
}

test('only elevates the final native service operation and reports its actual result', async t => {
  const {root, stage} = await fixture(t);
  const env = {SystemRoot: root};
  const messages = [];
  const log = {output: text => messages.push(text)};
  const calls = [];
  const launch = (cmd, args, childEnv) => {
    assert.equal(path.basename(cmd), 'powershell.exe');
    if (childEnv.DESKONNECT_SERVICE_COMMAND) {
      assert.match(args.at(-1), /Verb = 'runas'/);
      const script = Buffer.from(childEnv.DESKONNECT_SERVICE_COMMAND, 'base64').toString('utf16le');
      assert.match(script, /New-Service/);
      assert.doesNotMatch(script, /msiexec|dotnet|wix/i);
      calls.push('elevate');
    } else {
      assert.match(args.at(-1), /Get-Service/);
      calls.push('verify');
    }
  };
  await installWindowsService(stage, root, env, log, launch);
  const manifest = JSON.parse(await readFile(path.join(root, 'service-files.json')));
  assert.deepEqual(manifest.map(item => item.name).sort(), ['deskonnect-core.exe', 'deskonnect-daemon.exe', 'plugins/qt.dll']);
  await uninstallWindowsService(env, log, launch);
  assert.deepEqual(calls, ['elevate', 'verify', 'elevate', 'verify']);
  assert.match(messages[0], /autorização/);
  await assert.rejects(uninstallWindowsService(env, log, () => {
    throw Object.assign(new Error(), {exitCode: 1223});
  }), /cancelada/);
});

const ps = process.env.DESKONNECT_TEST_POWERSHELL || (process.platform === 'win32' ? 'powershell.exe' : 'pwsh');
const available = spawnSync(ps, ['-NoProfile', '-Command', 'exit 0']).status === 0;

test('native transaction copies verified files, restores a failed update and removes only an owned installation',
  {skip: !available}, async t => {
    const {root, stage} = await fixture(t);
    const installRoot = path.join(root, 'protected');
    const current = path.join(installRoot, 'app', 'deskonnect-daemon.exe');
    const state = path.join(root, 'mock-service');
    const env = {SystemRoot: root};
    const log = {output() {}};
    let failStart = false;
    let tamper = false;
    // Exercise the actual transaction and filesystem. Substitute only SCM, UAC and Program Files.
    const launch = async (_, args, childEnv) => {
      if (!childEnv.DESKONNECT_SERVICE_COMMAND) return;
      const script = Buffer.from(childEnv.DESKONNECT_SERVICE_COMMAND, 'base64').toString('utf16le');
      const transaction = script.slice(script.indexOf('# SPDX'), script.lastIndexOf('$root = Join-Path ([Environment]'));
      const invocation = script.slice(script.lastIndexOf('Invoke-DaemonChange '));
      const mocks = `
function Get-NetFirewallRule { if (Test-Path "$env:TEST_STATE.rule") { return [pscustomobject]@{Name='NoctaCore.Deskonnect.CLI.Server'} } }
function Get-NetFirewallApplicationFilter { @{ Program=[IO.File]::ReadAllLines("$env:TEST_STATE.rule")[0] } }
function Remove-NetFirewallRule { Remove-Item -LiteralPath "$env:TEST_STATE.rule" }
function Save-TestFirewallRule($Program, $Profile, $RemoteAddress, $Protocol, $Direction, $Action, $Name, $PolicyStore) {
  if ($Name -ne 'NoctaCore.Deskonnect.CLI.Server' -or $PolicyStore -ne 'PersistentStore') { throw 'unexpected firewall rule' }
  if (($Profile -join ',') -ne 'Private,Public' -or $RemoteAddress -ne 'LocalSubnet' -or $Protocol -ne 'TCP' -or
      $Direction -ne 'Inbound' -or $Action -ne 'Allow') { throw 'unexpected firewall scope' }
  [IO.File]::WriteAllText("$env:TEST_STATE.rule", $Program + [char]10 + ($Profile -join ','))
}
function New-NetFirewallRule($Program, $Profile, $RemoteAddress, $Protocol, $Direction, $Action, $Name, $PolicyStore, $DisplayName) {
  if (Test-Path "$env:TEST_STATE.rule") { throw 'duplicate firewall rule' }
  Save-TestFirewallRule @PSBoundParameters
}
function Set-NetFirewallRule($Program, $Profile, $RemoteAddress, $Protocol, $Direction, $Action, $Name, $PolicyStore) {
  if (!(Test-Path "$env:TEST_STATE.rule")) { throw 'missing firewall rule' }
  Save-TestFirewallRule @PSBoundParameters
}
function Get-Daemon {
  if (Test-Path -LiteralPath $env:TEST_STATE) {
    return (Get-Content -LiteralPath $env:TEST_STATE -Raw | ConvertFrom-Json)
  }
}
function Register-Daemon($image) {
  @{ PathName=$image; State='Stopped' } | ConvertTo-Json | Set-Content -LiteralPath $env:TEST_STATE
}
function Stop-Daemon {
  $s = Get-Daemon; $s.State='Stopped'; $s | ConvertTo-Json | Set-Content -LiteralPath $env:TEST_STATE
}
function Start-Daemon {
  if ($env:TEST_FAIL -eq 'true' -and [IO.File]::ReadAllText((Join-Path $current 'deskonnect-daemon.exe')) -eq 'update') { throw 'start failed' }
  $s = Get-Daemon; $s.State='Running'; $s | ConvertTo-Json | Set-Content -LiteralPath $env:TEST_STATE
}
function Remove-Daemon { Remove-Item -LiteralPath $env:TEST_STATE }
$root = $env:TEST_ROOT
`;
      if (tamper) await writeFile(path.join(stage, 'deskonnect-daemon.exe'), 'tampered');
      const code = Buffer.from(transaction + mocks + invocation, 'utf16le').toString('base64');
      const result = spawnSync(ps, ['-NoProfile', '-NonInteractive', '-EncodedCommand', code], {
        env: {...process.env, TEST_ROOT: installRoot, TEST_STATE: state, TEST_FAIL: String(failStart)}, encoding: 'utf8'
      });
      if (result.status !== 0) throw Object.assign(new Error(result.stderr), {exitCode: result.status});
    };
    const install = async () => installWindowsService(stage, await mkdtemp(path.join(root, 'work')), env, log, launch);
    const remove = () => uninstallWindowsService(env, log, launch);
    await install();
    const core = path.join(installRoot, 'app', 'deskonnect-core.exe');
    assert.equal(await readFile(state + '.rule', 'utf8'), core + '\nPrivate,Public');
    await writeFile(state + '.rule', core + '\nPrivate');
    assert.equal(await readFile(current, 'utf8'), 'first build');
    assert.equal(await readFile(path.join(installRoot, 'app/plugins/qt.dll'), 'utf8'), 'first build');
    await assert.rejects(access(path.join(installRoot, 'app/deskonnect-desktop.exe')));
    await writeFile(path.join(stage, 'deskonnect-daemon.exe'), 'update');
    failStart = true;
    await assert.rejects(install(), /registrar ou iniciar/);
    assert.equal(await readFile(current, 'utf8'), 'first build');
    assert.equal(JSON.parse(await readFile(state)).State, 'Running');
    failStart = false;
    await install();
    assert.equal(await readFile(state + '.rule', 'utf8'), core + '\nPrivate,Public');
    assert.equal(await readFile(current, 'utf8'), 'update');
    tamper = true;
    await assert.rejects(install(), /verificar ou copiar/);
    assert.equal(await readFile(current, 'utf8'), 'update');
    await remove();
    await remove();
    await assert.rejects(access(installRoot));
    await assert.rejects(access(state + '.rule'));
    await writeFile(state, JSON.stringify({PathName: 'foreign', State: 'Running'}));
    await assert.rejects(remove(), /outra instalação/);
    assert.equal(JSON.parse(await readFile(state)).PathName, 'foreign');
  });
