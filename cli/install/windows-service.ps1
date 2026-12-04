# SPDX-License-Identifier: MIT
# Invoked in native Windows PowerShell after UAC. Parameters are bound by the CLI.
function Register-Daemon($image) {
    New-Service -Name Deskonnect -BinaryPathName $image -DisplayName Deskonnect -StartupType Automatic | Out-Null
}
function Get-Daemon {
    Get-CimInstance -ClassName Win32_Service -Filter "Name='Deskonnect'"
}
function Stop-Daemon {
    Stop-Service -Name Deskonnect
    (Get-Service Deskonnect).WaitForStatus('Stopped', [TimeSpan]::FromSeconds(30))
}
function Start-Daemon {
    Start-Service -Name Deskonnect
    (Get-Service Deskonnect).WaitForStatus('Running', [TimeSpan]::FromSeconds(30))
}
function Remove-Daemon {
    $sc = Join-Path ([Environment]::SystemDirectory) 'sc.exe'
    & $sc delete Deskonnect | Out-Null
    if ($LASTEXITCODE -ne 0) { throw 'delete service' }
    for ($i = 0; $i -lt 100; $i++) {
        if (!(Get-Daemon)) { return }
        Start-Sleep -Milliseconds 100
    }
    throw 'service pending deletion'
}
function Update-ServerFirewall($remove) {
    $name = 'NoctaCore.Deskonnect.CLI.Server'
    $core = Join-Path $current 'deskonnect-core.exe'
    $scope = @{
        PolicyStore = 'PersistentStore'
        Name = $name
        Direction = 'Inbound'
        Action = 'Allow'
        Profile = @('Private', 'Public')
        RemoteAddress = 'LocalSubnet'
        Protocol = 'TCP'
        Program = $core
    }
    $rule = Get-NetFirewallRule -PolicyStore PersistentStore | Where-Object Name -eq $name
    if ($rule) {
        if (($rule | Get-NetFirewallApplicationFilter).Program -ne $core) { throw 'foreign firewall rule' }
        if ($remove) { $rule | Remove-NetFirewallRule }
        else { Set-NetFirewallRule @scope | Out-Null }
    } elseif (!$remove) {
        New-NetFirewallRule @scope -DisplayName 'Deskonnect CLI Server (LAN)' | Out-Null
    }
}
function Clear-Directory($dir) {
    if ([IO.Directory]::Exists($dir)) { [IO.Directory]::Delete($dir, $true) }
}
function Stage-Files {
    $bytes = [IO.File]::ReadAllBytes($Manifest)
    $hash = [BitConverter]::ToString([Security.Cryptography.SHA256]::Create().ComputeHash($bytes)).Replace('-', '')
    if ($hash -ne $Digest) { throw 'manifest changed' }
    $items = [Text.Encoding]::UTF8.GetString($bytes) | ConvertFrom-Json
    foreach ($file in $items) {
        $relative = $file.name
        if ($relative -notmatch '^(deskonnect-(daemon|core)\.exe|(?:[\w.-]+/)*[\w.-]+\.dll)$' -or
            ($relative.Split('/') | Where-Object { $_ -in '.', '..' -or $_.EndsWith('.') })) { throw 'invalid path' }
        $dest = Join-Path $next $relative
        [IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($dest)) | Out-Null
        $inputFile = [IO.File]::OpenRead($file.source)
        try {
            $algorithm = [Security.Cryptography.SHA256]::Create()
            try { $hash = [BitConverter]::ToString($algorithm.ComputeHash($inputFile)).Replace('-', '') }
            finally { $algorithm.Dispose() }
            if ($hash -ne $file.sha256) { throw 'file changed' }
            $inputFile.Position = 0
            $out = [IO.File]::Open($dest, 'CreateNew', 'Write', 'None')
            try { $inputFile.CopyTo($out) } finally { $out.Dispose() }
        } finally { $inputFile.Dispose() }
    }
    [IO.File]::WriteAllText((Join-Path $next 'qt.conf'), "[Paths]`r`nPlugins = plugins`r`n")
}

function Invoke-DaemonChange($Mode, $Manifest, $Digest, $root) {
    $ErrorActionPreference = 'Stop'
    $current = Join-Path $root 'app'
    $previous = Join-Path $root 'previous'
    $next = Join-Path $root 'next'
    $image = '"' + (Join-Path $current 'deskonnect-daemon.exe') + '"'
    $marker = Join-Path $root '.deskonnect-owner'
    $owner = 'NoctaCore/Deskonnect CLI service v1'
    $code = 80
    try {
        # Cross-session lock under an administrator-owned parent. Released even on process exit.
        $lock = [IO.FileStream]::new(($root + '.lock'), 'OpenOrCreate', 'ReadWrite', 'None', 4096, 'DeleteOnClose')
        $code = 81
        $service = Get-Daemon
        $owned = [IO.Directory]::Exists($root) -and [IO.File]::Exists($marker) -and
            [IO.File]::ReadAllText($marker) -ceq $owner
        if (($service -and (!$owned -or $service.PathName -ne $image)) -or
            ([IO.Directory]::Exists($root) -and !$owned)) { throw 'foreign installation' }

        if ($Mode -eq 'remove') {
            $code = 82
            if ($service) {
                Stop-Daemon
                Remove-Daemon
            }
            if ($owned) {
                $code = 86
                Update-ServerFirewall $true
                $code = 82
                Clear-Directory $root
            }
            exit 0
        }
        if ($Mode -ne 'install') { throw 'unexpected operation' }
        $code = 83
        if (!$owned) {
            [IO.Directory]::CreateDirectory($root) | Out-Null
            [IO.File]::WriteAllText($marker, $owner)
        }
        # A previous directory survives an interrupted replacement. Restore it before retrying.
        if ([IO.Directory]::Exists($previous)) {
            if (![IO.Directory]::Exists($current)) { [IO.Directory]::Move($previous, $current) }
            elseif (!$service -or $service.State -eq 'Running') { Clear-Directory $previous }
            else {
                Stop-Daemon
                Clear-Directory $current
                [IO.Directory]::Move($previous, $current)
            }
        }
        Clear-Directory $next
        Stage-Files
        $wasRunning = $service -and $service.State -ne 'Stopped'
        $created = $false
        $swapped = $false
        $code = 84
        try {
            if ($service) { Stop-Daemon }
            if ([IO.Directory]::Exists($current)) { [IO.Directory]::Move($current, $previous) }
            [IO.Directory]::Move($next, $current)
            $swapped = $true
            if (!$service) {
                Register-Daemon $image
                $created = $true
            }
            Start-Daemon
            $code = 86
            Update-ServerFirewall $false
        } catch {
            try {
                if ($swapped -and ($created -or $service)) { Stop-Daemon }
                if ($created) { Remove-Daemon }
                if ($swapped) { Clear-Directory $current }
                if ([IO.Directory]::Exists($previous)) { [IO.Directory]::Move($previous, $current) }
                if ($wasRunning) { Start-Daemon }
            } catch { $code = 85 }
            throw
        }
        Clear-Directory $previous
        exit 0
    } catch { exit $code }
    finally { if ($lock) { $lock.Dispose() } }
}
