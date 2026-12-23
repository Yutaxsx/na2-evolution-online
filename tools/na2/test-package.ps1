# Starts the finished package on this Windows machine and checks that the start window comes up.
# Runs on a copy, so the package itself stays clean. Needs no BIOS and no disc image, so no game is started.
param([string]$Package = 'dist\NA2EvolutionOnline')
$ErrorActionPreference = 'Stop'
$src = (Resolve-Path $Package).Path
Write-Host '--- Files'
Get-ChildItem $src -File | ForEach-Object { '{0,12:N0}  {1}' -f $_.Length, $_.Name }
Get-ChildItem $src -Directory | ForEach-Object {
    $f = @(Get-ChildItem $_.FullName -Recurse -File)
    '{0,12:N0}  {1}\ ({2} files)' -f ($f | Measure-Object Length -Sum).Sum, $_.Name, $f.Count
}
Get-ChildItem (Join-Path $src 'QtPlugins') -Recurse -File -ErrorAction SilentlyContinue | ForEach-Object { '  ' + $_.FullName.Substring($src.Length + 1) }
$bad = @(Get-ChildItem $src -Recurse -File | Where-Object { $_.Extension -in '.iso', '.rom0', '.ps2', '.p2s' })
if ($bad) { throw "Files that must not be in the package: $bad" }

$work = Join-Path $env:RUNNER_TEMP 'na2test'
$copies = 1, 2 | ForEach-Object { Copy-Item $src "$work$_" -Recurse; "$work$_" }
# Only Windows itself in the PATH, like on a player's PC.
$env:PATH = "$env:SystemRoot\System32;$env:SystemRoot"
$procs = @($copies | ForEach-Object { Start-Process (Join-Path $_ 'NA2EvolutionOnline.exe') -WorkingDirectory $_ -PassThru; Start-Sleep 3 })
Start-Sleep 20
$ok = $true
foreach ($p in $procs) {
    $p.Refresh()
    if ($p.HasExited) { Write-Host ('CLOSED BY ITSELF, code 0x{0:X8}' -f $p.ExitCode); $ok = $false; continue }
    Write-Host "Window: '$($p.MainWindowTitle)'  responding: $($p.Responding)"
    if ($p.MainWindowTitle -ne 'NA2 Evolution Online' -or -not $p.Responding) { $ok = $false }
    $own = Split-Path $p.Path
    Write-Host '--- DLLs from outside the package and Windows'
    $p.Modules | Where-Object { $_.FileName -notlike "$own*" -and $_.FileName -notlike "$env:SystemRoot*" } | ForEach-Object { '  ' + $_.FileName }
}
foreach ($c in $copies) { Get-ChildItem (Join-Path $c 'logs') -File -ErrorAction SilentlyContinue | ForEach-Object { "--- $($_.FullName)"; Get-Content $_.FullName -Tail 25 } }
$procs | Where-Object { -not $_.HasExited } | Stop-Process -Force
if (-not $ok) { throw 'The start window did not come up.' }
Write-Host 'Start window OK in two copies at the same time.'
