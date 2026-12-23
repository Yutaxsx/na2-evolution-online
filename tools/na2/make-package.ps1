# Puts the Windows package of NA2 Evolution Online together from a finished "Release Clang" x64 build.
# It never contains a BIOS or a disc image.
param([string]$Out = 'dist\NA2EvolutionOnline')
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$bin = Join-Path $repo 'bin'
$outDir = Join-Path $repo $Out
$exe = Join-Path $bin 'pcsx2-qtx64-clang.exe'
if (-not (Test-Path $exe)) { throw "Build missing: $exe" }
if (Test-Path $outDir) { Remove-Item $outDir -Recurse -Force }
New-Item -ItemType Directory -Force $outDir | Out-Null

Get-ChildItem $bin -File -Filter *.dll | Copy-Item -Destination $outDir
Copy-Item $exe (Join-Path $outDir 'NA2EvolutionOnline.exe')
foreach ($dir in 'QtPlugins', 'D3D12', 'resources', 'translations', 'docs') {
    if (Test-Path (Join-Path $bin $dir)) { Copy-Item (Join-Path $bin $dir) (Join-Path $outDir $dir) -Recurse }
}
Get-ChildItem $outDir -Recurse -Include *.pdb, *.lib, *.exp, *.ilk | Remove-Item -Force

# Smaller download. The emulator's own windows are hardly seen here (the start window has its own two
# languages): only the Portuguese, Spanish and English texts stay. FFmpeg is only needed to record videos
# from inside the emulator, which this package does not offer (the program loads it on demand).
Get-ChildItem (Join-Path $outDir 'translations') -File -ErrorAction SilentlyContinue |
    Where-Object { $_.BaseName -notmatch '_(pt|es|en)([-_]|$)' } | Remove-Item -Force
Get-ChildItem $outDir -File | Where-Object { $_.Name -match '^(avcodec|avformat|avutil|swresample|swscale)-\d+\.dll$' } | Remove-Item -Force

# Qt configuration: plugins next to the program.
Get-ChildItem $bin -File -Filter *.conf | Copy-Item -Destination $outDir

# Visual C++ runtime next to the program (allowed by Microsoft's redistribution terms).
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs = & $vswhere -latest -products * -property installationPath
$crt = Get-ChildItem (Join-Path $vs 'VC\Redist\MSVC') -Recurse -Directory -Filter 'Microsoft.VC*.CRT' |
    Where-Object { $_.FullName -match '\\x64\\' -and $_.FullName -notmatch 'debug|onecore|spectre' } |
    Sort-Object FullName -Descending | Select-Object -First 1
if (-not $crt) { throw 'Visual C++ runtime not found.' }
Get-ChildItem $crt.FullName -Filter *.dll | Copy-Item -Destination $outDir

# Everything stays in this folder: settings, BIOS, memory cards, logs.
Set-Content (Join-Path $outDir 'portable.txt') '' -Encoding ascii
foreach ($dir in 'bios', 'memcards', 'logs', 'inis') { New-Item -ItemType Directory -Force (Join-Path $outDir $dir) | Out-Null }
Copy-Item (Join-Path $PSScriptRoot 'package\inis\PCSX2.ini') (Join-Path $outDir 'inis\PCSX2.ini')
$utf8bom = New-Object System.Text.UTF8Encoding($true)
foreach ($name in 'LEIA-ME.txt', 'README.txt') {
    $text = [System.IO.File]::ReadAllText((Join-Path $PSScriptRoot "package\$name")) -replace "`r?`n", "`r`n"
    [System.IO.File]::WriteAllText((Join-Path $outDir $name), $text, $utf8bom)
}

# Licenses: GPL text, and the licenses of the Rust crates in 3rdparty/ggrs-capi.
Copy-Item (Join-Path $repo 'COPYING.GPLv3') (Join-Path $outDir 'LICENSE-GPLv3.txt')
$cargo = if ($env:CARGO_HOME) { $env:CARGO_HOME } else { Join-Path $env:USERPROFILE '.cargo' }
$licenses = Join-Path $outDir 'docs\rust-licenses'
New-Item -ItemType Directory -Force $licenses | Out-Null
$lock = Get-Content (Join-Path $repo '3rdparty\ggrs-capi\Cargo.lock') -Raw
foreach ($m in [regex]::Matches($lock, '(?ms)^\[\[package\]\]\s*name = "([^"]+)"\s*version = "([^"]+)"(.*?)(?=^\[\[package\]\]|\z)')) {
    if ($m.Groups[3].Value -notmatch 'source = "registry') { continue }
    $id = '{0}-{1}' -f $m.Groups[1].Value, $m.Groups[2].Value
    $src = Get-ChildItem (Join-Path $cargo 'registry\src') -Directory -ErrorAction SilentlyContinue |
        ForEach-Object { Join-Path $_.FullName $id } | Where-Object { Test-Path $_ } | Select-Object -First 1
    if (-not $src) { continue } # not used on Windows
    $files = Get-ChildItem $src -File | Where-Object { $_.Name -match '^(LICEN[CS]E|COPYING|NOTICE|UNLICENSE|COPYRIGHT)' }
    if ($files) {
        $dest = Join-Path $licenses $id
        New-Item -ItemType Directory -Force $dest | Out-Null
        $files | Copy-Item -Destination $dest
    }
}
$commit = (git -C $repo rev-parse HEAD).Trim()
$url = if ($env:GITHUB_REPOSITORY) { "https://github.com/$($env:GITHUB_REPOSITORY)" } else { '(this repository)' }
Set-Content (Join-Path $outDir 'SOURCE.txt') @(
    'Source of this program (GPL-3.0-or-later):', "$url, commit $commit",
    'Based on Mawarunco (https://github.com/rmikorow/mawarunco) and PCSX2 2.8.2 (https://github.com/PCSX2/pcsx2).') -Encoding ascii
Write-Host ('Package: {0:N0} MB' -f ((Get-ChildItem $outDir -Recurse -File | Measure-Object Length -Sum).Sum / 1MB))
