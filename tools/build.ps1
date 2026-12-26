# One-step build. Does only the steps whose inputs changed.
#   build           nsmbw3ds.cia and nsmbw3ds_full.cia
#   build quick     nsmbw3ds.cia only
#   build install   nsmbw3ds.cia, then installs it in Azahar
#   build trace     nsmbw3ds_trace.cia, for readable crash reports
#   build pc        build\pc\nsmbw_pc.exe
param([string]$What = 'all')
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
Set-Location $root
$clock = [Diagnostics.Stopwatch]::StartNew()

function Stop-Build($text) { Write-Host "`nBUILD FAILED: $text" -ForegroundColor Red; exit 1 }
function Write-Step($text) { Write-Host "`n== $text" -ForegroundColor Cyan }

function Find-Python {
    $all = @(Get-Command python, py -CommandType Application -ErrorAction SilentlyContinue |
             Where-Object { $_.Source -notlike '*\WindowsApps\*' } | ForEach-Object { $_.Source })
    $all += @(Get-ChildItem "$env:LOCALAPPDATA\Programs\Python\Python3*\python.exe", "$env:ProgramFiles\Python3*\python.exe" -ErrorAction SilentlyContinue |
              Sort-Object { [int]($_.Directory.Name -replace '\D') } -Descending | ForEach-Object { $_.FullName })
    if (!$all) { Stop-Build 'Python 3.10 or later is not installed: https://www.python.org/' }
    $all[0]
}

if ($What -notin 'all', 'quick', 'install', 'trace', 'pc') { Stop-Build "unknown option '$What'. Use: build, build quick, build install, build trace or build pc" }

# Check the tools first, not after minutes of work.
if ($What -ne 'pc') {
    $dkp = 'C:\devkitPro'
    if ($env:DEVKITPRO -match '^[A-Za-z]:') { $dkp = $env:DEVKITPRO }
    $bash = Join-Path $dkp 'msys2\usr\bin\bash.exe'
    if (!(Test-Path $bash)) { Stop-Build "devkitPro not found in ${dkp}: https://devkitpro.org/wiki/Getting_Started (group 3ds-dev)" }
    if (!(Test-Path 'tools\bin\makerom.exe')) { Stop-Build 'tools\bin\makerom.exe is missing (removed by the antivirus?): git checkout tools/bin/makerom.exe' }
}
$azahar = "$env:ProgramFiles\Azahar\azahar.exe"
if ($What -eq 'install' -and !(Test-Path $azahar)) { Stop-Build "Azahar not found: $azahar" }

if (!(Test-Path 'game\sys')) {
    if (!(Test-Path 'nsmbwii.iso')) { Stop-Build 'put your disc image in the project folder as nsmbwii.iso' }
    Write-Step 'Extracting the disc'
    & (Find-Python) tools\extract_disc.py nsmbwii.iso game
    if ($LASTEXITCODE) { Stop-Build 'extracting the disc' }
}

# The recompiler rewrites rel_image.bin on every run, at the end: its date is
# the date of the generated code.
$image = 'build\gen\rel_image.bin'
$inputs = @(Get-ChildItem recomp -Recurse -Filter *.py) + @(Get-ChildItem config\hle.txt, config\symbols.txt)
$newest = ($inputs | Measure-Object LastWriteTimeUtc -Maximum).Maximum
if (!(Test-Path $image) -or (Get-Item $image).LastWriteTimeUtc -lt $newest) {
    Write-Step 'Recompiling the game code (about 2 minutes)'
    & (Find-Python) -m recomp game build/gen
    if ($LASTEXITCODE) { Stop-Build 'recompiling the game code' }
}

# The banner on the HOME Menu: the logo and the sound of the Wii channel.
$banner = 'build\banner.bnr'
if ($What -ne 'pc' -and (Test-Path 'game\files\opening.bnr') -and
    (!(Test-Path $banner) -or (Get-Item $banner).LastWriteTimeUtc -lt (Get-Item 'tools\make_banner.py').LastWriteTimeUtc)) {
    & (Find-Python) tools\make_banner.py game/files/opening.bnr build/banner.bnr
    if ($LASTEXITCODE) { Write-Host 'No banner from the disc: the one in assets is used.' }
}

# The game data that the PC build reads and the full CIA packs.
if ($What -in 'all', 'pc') {
    New-Item -ItemType Directory -Force pcdata | Out-Null
    if (!(Test-Path 'pcdata\game.iso')) {
        if (!(Test-Path 'nsmbwii.iso')) { Stop-Build 'put your disc image in the project folder as nsmbwii.iso' }
        Copy-Item nsmbwii.iso pcdata\game.iso
    }
    Copy-Item $image pcdata\rel_image.bin -Force
}

if ($What -eq 'pc') {
    Write-Step 'Building for Windows'
    & (Find-Python) tools\build_pc.py
    if ($LASTEXITCODE) { Stop-Build 'compiler errors are above' }
    $made = @('build\pc\nsmbw_pc.exe')
} else {
    $target = 'cia TRACE=0'; $made = @('nsmbw3ds.cia')
    if ($What -eq 'trace') { $target = 'cia TRACE=1'; $made = @('nsmbw3ds_trace.cia') }
    if ($What -eq 'all') { $target = 'cia TRACE=0 && make cia-full TRACE=0'; $made += 'nsmbw3ds_full.cia' }
    Write-Step 'Building for the 3DS (5 to 10 minutes if the game code changed)'
    $env:NSMBW_ROOT = $root
    # single quotes: bash expands NSMBW_ROOT, so any folder name works
    & $bash -lc ('cd \"$NSMBW_ROOT\" && make -j' + $env:NUMBER_OF_PROCESSORS + ' ' + $target)
    if ($LASTEXITCODE) { Stop-Build 'compiler errors are above' }
}

if ($What -eq 'install') {
    Write-Step 'Installing in Azahar'
    & $azahar --install (Join-Path $root 'nsmbw3ds.cia') | Out-Host
    if ($LASTEXITCODE) { Stop-Build 'Azahar did not install the CIA' }
}

Write-Host "`nDONE in $([int]$clock.Elapsed.TotalSeconds) s" -ForegroundColor Green
foreach ($f in $made) { '  {0}  ({1:n0} MB)' -f (Join-Path $root $f), ((Get-Item $f).Length / 1MB) }
if ($What -ne 'pc') { Write-Host '  Built from your own disc: do not share.' }
exit 0
