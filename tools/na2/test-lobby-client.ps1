# Runs the match search client of the finished package (WinHTTP on Windows) against the meeting point on
# this machine (tools/na2/lobby on the local Workers runtime): every kind of request, among them one that
# the server holds for $Hold seconds, one that ends when a player joins and one that is cancelled.
# Needs Node.js. No BIOS and no disc image: no game is started.
param([string]$Package = 'dist\NA2EvolutionOnline', [int]$Hold = 20)
$ErrorActionPreference = 'Stop'
$src = (Resolve-Path $Package).Path
$lobby = (Resolve-Path 'tools\na2\lobby').Path

# The server.
$env:CI = 'true'
$env:WRANGLER_SEND_METRICS = 'false'
Push-Location $lobby
npm install --no-audit --no-fund wrangler
if ($LASTEXITCODE -ne 0) { throw 'npm install failed.' }
Pop-Location
$server = Start-Process cmd.exe -WorkingDirectory $lobby -WindowStyle Hidden -PassThru -ArgumentList '/c',
    'npx wrangler dev --var ALLOW_PRIVATE:1 --var COUNTS_TTL:0 --ip 127.0.0.1 --port 8787 --show-interactive-dev-session=false > wrangler.log 2>&1'
$up = $false
foreach ($i in 1..120) {
    try { if ((Invoke-RestMethod 'http://127.0.0.1:8787/' -TimeoutSec 3).ok) { $up = $true; break } } catch { Start-Sleep 1 }
}
try {
    if (-not $up) { throw 'The local server did not start.' }

    # The program, on a copy of the package, with the self-test switched on.
    $work = Join-Path $env:RUNNER_TEMP 'na2lobbytest'
    Copy-Item $src $work -Recurse
    $ini = Join-Path $work 'inis\PCSX2.ini'
    $text = Get-Content $ini -Raw
    if ($text -notmatch '(?m)^LobbyUrl[ \t]*=') { throw 'No LobbyUrl line in the package settings.' }
    $text = $text -replace '(?m)^LobbyUrl[ \t]*=[^\r\n]*', "LobbyUrl = http://127.0.0.1:8787`r`nLobbySelfTest = $Hold"
    Set-Content $ini $text -NoNewline
    $result = Join-Path $work 'logs\lobbytest.txt'
    $program = Start-Process (Join-Path $work 'NA2EvolutionOnline.exe') -WorkingDirectory $work -PassThru
    foreach ($i in 1..($Hold * 3 + 90)) { if ((Test-Path $result) -or $program.HasExited) { break }; Start-Sleep 1 }
    Start-Sleep 1
    Write-Host '--- Result'
    if (Test-Path $result) { Get-Content $result } else { Write-Host 'No result file.' }
    Write-Host '--- Log of the program'
    Get-Content (Join-Path $work 'logs\emulog.txt') -Tail 30 -ErrorAction SilentlyContinue
    if (-not $program.HasExited) { Stop-Process $program -Force }
    if (-not (Test-Path $result) -or -not (Select-String -Path $result -Pattern 'LOBBYTEST RESULT: OK' -SimpleMatch -Quiet)) {
        throw 'The match search client failed against the local server.'
    }
    Write-Host 'Match search client OK on Windows.'
}
finally {
    Write-Host '--- Log of the server'
    Get-Content (Join-Path $lobby 'wrangler.log') -Tail 40 -ErrorAction SilentlyContinue
    & taskkill.exe /PID $server.Id /T /F 2>&1 | Out-Null
}
