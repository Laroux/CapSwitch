# Run in PowerShell 7 on Windows. The fault-injection build passes all keys through.
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
& .\build.cmd
if ($LASTEXITCODE) {throw 'Production build failed'}
& .\build.cmd test
if ($LASTEXITCODE) {throw 'Test build failed'}
$prod = (Resolve-Path .\build\CapSwitch2-x86.exe).Path
$run = Join-Path $PSScriptRoot ('build\checks ' + [guid]::NewGuid().ToString('N'))
$box = [IO.Directory]::CreateDirectory($run).FullName
$exe = Join-Path $box CapSwitchChecks.exe
Copy-Item .\build\CapSwitchChecks.exe $exe
function Start-Check([string]$arg,[int]$expected=0,[string]$file=$exe) {
    $p=Start-Process $file -ArgumentList $arg -WorkingDirectory $box -WindowStyle Hidden -PassThru
    if (!$p.WaitForExit(15000) -or $p.ExitCode -ne $expected) {
        throw "$arg expected $expected, got $($p.ExitCode)"
    }
}
function Get-Copies {
    Get-Process CapSwitchChecks -ErrorAction SilentlyContinue | Where-Object Path -eq $exe
}
function Wait-Until([scriptblock]$condition,[int]$seconds=10) {
    $timer=[Diagnostics.Stopwatch]::StartNew()
    while (!(& $condition)) {
        if ($timer.Elapsed.TotalSeconds -gt $seconds) {throw "Timeout waiting for $condition"}
        Start-Sleep -Milliseconds 100
    }
}
function Start-Pair {
    $script:super=Start-Process $exe -WorkingDirectory $box -WindowStyle Hidden -PassThru
    Wait-Until { @(Get-Copies).Count -eq 2 }
    Start-Check /status
    $script:worker=Get-Copies | Where-Object Id -ne $super.Id
}
function Set-Fault([string]$name) {
    [IO.File]::WriteAllText((Join-Path $box $name),'')
}
if (Get-Process CapSwitchChecks -ErrorAction SilentlyContinue) {throw 'Another test is running'}
$oldLocal=$env:LOCALAPPDATA
$oldDir=$env:CAPS_TEST_DIR
try {
    Start-Check /test 0 $prod
    $version=(Get-Item $prod).VersionInfo.FileVersion
    $out=Join-Path $box version.txt
    $v=Start-Process $prod -ArgumentList /version -RedirectStandardOutput $out -WindowStyle Hidden -Wait -PassThru
    if ($v.ExitCode -or !$version -or (Get-Content $out -Raw).Trim() -ne "CapSwitch $version") {throw 'Version mismatch'}
    Write-Output "Release binary $version passed /test and /version"
    $env:CAPS_TEST_DIR=$box
    $env:LOCALAPPDATA=Join-Path $box (('a'*108)+'\'+('b'*108)+'\'+[char]0x0416)
    $logs=[IO.Directory]::CreateDirectory((Join-Path $env:LOCALAPPDATA CapSwitch2)).FullName
    $log=Join-Path $logs events.log
    Start-Check /unknown 10
    Start-Check /stop 2
    Start-Check /status 1
    Start-Check /install
    Start-Check /install
    $link=Join-Path $box CapSwitchChecks.lnk
    if (!(Test-Path $link)) {throw 'No shortcut'}
    Start-Check /uninstall
    if (Test-Path $link) {throw 'Shortcut survived'}
    [IO.File]::WriteAllText($link,'not a shortcut')
    Start-Check /install 17
    Start-Check /uninstall 17
    if ([IO.File]::ReadAllText($link) -ne 'not a shortcut') {throw 'Shortcut conflict'}
    Write-Output 'Shortcut creation, removal and conflict checks passed'
    [IO.File]::WriteAllBytes($log,[byte[]]::new(1048576))
    $reader=[IO.File]::Open($log,'Open','Read','ReadWrite')
    try {
        Start-Pair
        if ((Get-Item $log).Length -le 1048576) {throw 'Lost entry during blocked rotation'}
    } finally { $reader.Dispose() }
    Set-Fault 'remove-hook.once'
    Wait-Until { Test-Path "$log.1" }
    Wait-Until { [IO.File]::ReadAllText($log).Contains('missing hook replaced') }
    if ($worker.HasExited) {throw 'Worker crashed during hook refresh'}
    if ([IO.File]::ReadAllText($log) -notmatch 'pid=\d+ Worker') {throw 'Missing log context'}
    Write-Output 'Long Unicode log path, locked rotation and automatic hook recovery passed'
    $dup=Start-Process $exe -WorkingDirectory $box -WindowStyle Hidden -PassThru
    if (!$dup.WaitForExit(3000) -or $dup.ExitCode) {throw 'Duplicate instance'}
    Stop-Process -InputObject $super -Force
    if (!$worker.WaitForExit(3000)) {throw 'Orphaned worker'}
    Start-Pair
    Stop-Process -InputObject $worker -Force
    Wait-Until { @(Get-Copies).Count -eq 2 }
    Start-Check /status
    Write-Output 'Duplicate launch and crash recovery passed'
    foreach ($fault in 'stall-hook.once','stall-worker.once') {
        $victim=Get-Copies | Where-Object Id -ne $super.Id
        Set-Fault $fault
        Wait-Until { !(Test-Path (Join-Path $box $fault)) }
        Start-Check /status 1
        if (!$victim.WaitForExit(6000)) {throw "No recovery from $fault"}
        Wait-Until { @(Get-Copies).Count -eq 2 } 15
        Start-Check /status
        Write-Output "Recovered from $fault"
    }
    Start-Check /restart
    Start-Check /status
    Start-Check /stop
    Set-Fault 'slow-start.once'
    $slow=Start-Process $exe -WorkingDirectory $box -WindowStyle Hidden -PassThru
    Wait-Until { !(Test-Path (Join-Path $box 'slow-start.once')) }
    Start-Check /stop
    if (!$slow.WaitForExit(3000)) {throw 'Lost stop during startup'}
    Start-Check /status 1
    if (Get-Copies) {throw 'Leaked process'}
    Write-Output 'Restart and concurrent stop/start passed'
} finally {
    if (Get-Copies) {
        try {Start-Check /stop} catch {Get-Copies | Stop-Process -Force}
    }
    $env:LOCALAPPDATA=$oldLocal
    $env:CAPS_TEST_DIR=$oldDir
}
