<#
  Rebuilds third_party\ffmpeg from official source. Not needed to build Trimmer:
  the resulting DLLs, headers and export lists are part of the source tree.

  Downloads FFmpeg and a private copy of MSYS2 into -WorkDir (about 4 GB when done;
  nothing is installed system-wide), checks both against the hashes below, and
  compiles. Expect 10 to 30 minutes. Delete the work folder afterwards if you like.
#>
param(
    [string]$WorkDir = (Join-Path $PSScriptRoot '..\.toolchain'),
    [string]$OutDir = (Join-Path $PSScriptRoot '..\third_party\ffmpeg'),
    [int]$Jobs = [Environment]::ProcessorCount
)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$ffVersion = '9.0.3'
$files = @(
    @{ Url = "https://ffmpeg.org/releases/ffmpeg-$ffVersion.tar.xz"; Sha256 = 'ca9648b3add91f598ae8fecdddc18d8e58adc210efff22fd14a3ed39664aa7da' },
    @{ Url = 'https://github.com/msys2/msys2-installer/releases/download/2026-12-16/msys2-base-x86_64-20261216.sfx.exe'; Sha256 = 'a05733f07e50a41649316ed7d850f50ecaf1750b2a1bfba3fd31f9d9dfe41024' }
)
New-Item -ItemType Directory -Force "$WorkDir\dl", "$WorkDir\src", $OutDir | Out-Null
$WorkDir = (Resolve-Path $WorkDir).Path; $OutDir = (Resolve-Path $OutDir).Path
foreach ($f in $files) {
    $f.Path = Join-Path "$WorkDir\dl" (Split-Path $f.Url -Leaf)
    if (-not (Test-Path $f.Path)) { Write-Host "Downloading $($f.Url)"; Invoke-WebRequest $f.Url -OutFile $f.Path -UseBasicParsing }
    if ((Get-FileHash $f.Path -Algorithm SHA256).Hash -ne $f.Sha256) { throw "Checksum mismatch: $($f.Path)" }
}
$msys = "$WorkDir\msys\msys64"
if (-not (Test-Path "$msys\usr\bin\bash.exe")) {
    New-Item -ItemType Directory -Force "$WorkDir\msys" | Out-Null
    & $files[1].Path -y "-o$WorkDir\msys" | Out-Null
}
# A clean environment keeps other compilers and MSYS copies on this PC out of the build.
$keep = 'SystemRoot', 'windir', 'SystemDrive', 'TEMP', 'TMP', 'ComSpec', 'NUMBER_OF_PROCESSORS'
$saved = @{}; Get-ChildItem env: | ForEach-Object { $saved[$_.Name] = $_.Value }
function Invoke-Msys([string]$command) {
    $env:RUN = $command   # as an argument, Windows PowerShell would strip its double quotes
    & "$msys\usr\bin\bash.exe" -lc '. <(printenv RUN)'
    if ($LASTEXITCODE -ne 0) { throw "Failed: $command" }
}
try {
    Get-ChildItem env: | Where-Object { $_.Name -notin $keep } | ForEach-Object { Remove-Item "env:$($_.Name)" -ErrorAction SilentlyContinue }
    $env:MSYSTEM = 'UCRT64'; $env:MSYS2_PATH_TYPE = 'minimal'; $env:HOME = '/home/build'; $env:JOBS = $Jobs
    $env:PATH = "$msys\usr\bin;$env:SystemRoot\System32"   # must exist, or MSYS2's first-run setup fails
    Invoke-Msys 'true'   # first start initialises the package keyring
    $p = 'mingw-w64-ucrt-x86_64-'
    $packages = @('make', 'nasm', 'diffutils', 'tar', 'xz') + ('gcc', 'pkgconf', 'nasm', 'x264', 'x265', 'libvpx', 'lame', 'mpg123', 'opus', 'libvorbis', 'libogg', 'dav1d', 'zlib' | ForEach-Object { $p + $_ })
    Invoke-Msys "pacman -Sy --needed --noconfirm --noprogressbar $($packages -join ' ')"
    $w = $WorkDir -replace '\\', '/'
    Invoke-Msys "cd `"`$(cygpath -u '$w')/src`" && { [ -d ffmpeg-$ffVersion ] || tar -xJf ../dl/ffmpeg-$ffVersion.tar.xz; }"
    Invoke-Msys "bash `"`$(cygpath -u '$($PSScriptRoot -replace '\\', '/')/build-ffmpeg.sh')`" '$w/src/ffmpeg-$ffVersion' '$w/build' '$($OutDir -replace '\\', '/')'"
    Invoke-Msys "{ echo 'FFmpeg $ffVersion (GPL configuration), linked with:'; pacman -Q | sed -n 's/^mingw-w64-ucrt-x86_64-//p' | grep -E '^(x264|x265|libvpx|lame|mpg123|opus|libvorbis|libogg|dav1d|zlib|gcc|winpthreads) '; } > `"`$(cygpath -u '$($OutDir -replace '\\', '/')')/VERSIONS.txt`""
}
finally {
    $saved.GetEnumerator() | ForEach-Object { Set-Item "env:$($_.Key)" $_.Value -ErrorAction SilentlyContinue }
}
Write-Host "Done. Now run build.ps1."
