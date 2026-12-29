<#
  Builds Trimmer and assembles the portable release.

    .\build.ps1              build + dist folder + zip
    .\build.ps1 -NoPackage   build only
    .\build.ps1 -Tests       also build tests\trimtest.exe

  Needs Visual Studio 2019 or later (or its Build Tools) with the C++ workload and
  a Windows 10/11 SDK. The FFmpeg DLLs come from third_party\ffmpeg; run
  scripts\build-ffmpeg.ps1 only if you want to rebuild those from source.
#>
param([switch]$NoPackage, [switch]$Tests)
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$obj = Join-Path $root 'build'
$ff = Join-Path $root 'third_party\ffmpeg'

function Invoke-Tool([string]$exe, [string[]]$arguments) {
    & $exe @arguments
    if ($LASTEXITCODE -ne 0) { throw "$exe failed with exit code $LASTEXITCODE" }
}

# --- compiler environment
if (-not (Get-Command cl.exe -ErrorAction SilentlyContinue)) {
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    if (-not (Test-Path $vswhere)) { throw 'Visual Studio with the C++ workload was not found.' }
    $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $vs) { throw 'Visual Studio is installed, but without the C++ workload.' }
    cmd /c "`"$vs\VC\Auxiliary\Build\vcvars64.bat`" >nul && set" | ForEach-Object {
        if ($_ -match '^([^=]+)=(.*)$') { Set-Item -Path "env:$($matches[1])" -Value $matches[2] }
    }
}
New-Item -ItemType Directory -Force $obj | Out-Null

# --- FFmpeg import libraries (made from the DLLs' export lists)
$dlls = @{}
foreach ($n in 'avutil', 'swresample', 'swscale', 'avcodec', 'avformat') {
    $dll = Get-ChildItem "$ff\bin\$n-*.dll" | Select-Object -First 1
    if (-not $dll) { throw "third_party\ffmpeg\bin\$n-*.dll is missing; run scripts\build-ffmpeg.ps1" }
    $dlls[$n] = $dll.Name
    $lib = "$obj\$n.lib"
    if (-not (Test-Path $lib) -or (Get-Item $lib).LastWriteTime -lt $dll.LastWriteTime) {
        Invoke-Tool lib @('/nologo', '/machine:x64', "/def:$ff\lib\$($dll.BaseName).def", "/name:$($dll.Name)", "/out:$lib")
    }
}

# --- shaders
Push-Location "$root\src"
try {
    Invoke-Tool fxc @('/nologo', '/O3', '/T', 'vs_4_0', '/E', 'vs', '/Vn', 'g_vs', '/Fh', "$obj\video_vs.h", 'video.hlsl') | Out-Null
    Invoke-Tool fxc @('/nologo', '/O3', '/T', 'ps_4_0', '/E', 'ps', '/Vn', 'g_ps', '/Fh', "$obj\video_ps.h", 'video.hlsl') | Out-Null

    $defs = $dlls.GetEnumerator() | ForEach-Object { "/DFF_DLL_$($_.Key.ToUpper())=L\`"$($_.Value)\`"" }
    $cl = @('/nologo', '/c', '/MP', '/std:c++17', '/utf-8', '/EHsc', '/O2', '/GL', '/Gy', '/MT', '/Zi', "/Fd$obj\trimmer.pdb", '/FS', '/W3', '/permissive-', '/DNDEBUG',
            '/D_CRT_SECURE_NO_WARNINGS', '/wd4244', '/wd4267', "/I$ff\include", "/I$obj", "/Fo$obj\") + $defs
    $engine = 'media', 'waveform', 'exporter', 'player', 'video'
    $ui = 'gfx', 'timeline', 'main'
    Invoke-Tool cl ($cl + ($engine + $ui | ForEach-Object { "$_.cpp" }))
    Invoke-Tool rc @('/nologo', "/fo$obj\app.res", 'app.rc')

    $libs = @('avutil.lib', 'swresample.lib', 'swscale.lib', 'avcodec.lib', 'avformat.lib' | ForEach-Object { "$obj\$_" }) +
            @('user32.lib', 'gdi32.lib', 'shell32.lib', 'ole32.lib', 'uuid.lib', 'advapi32.lib', 'comctl32.lib', 'uxtheme.lib', 'dwmapi.lib',
              'd3d11.lib', 'dxguid.lib', 'winmm.lib', 'delayimp.lib')
    # Everything that only matters once a file is open is loaded on demand.
    $delay = @($dlls.Values) + 'd3d11.dll', 'winmm.dll' | ForEach-Object { "/DELAYLOAD:$_" }
    $link = @('/nologo', '/DEBUG', '/PDBALTPATH:%_PDB%', '/LTCG', '/OPT:REF', '/OPT:ICF', '/DYNAMICBASE', '/NXCOMPAT', '/ignore:4199') + $delay
    Invoke-Tool link ($link + @('/SUBSYSTEM:WINDOWS,10.0', '/MANIFEST:NO', "/OUT:$obj\Trimmer.exe") +
        ($engine + $ui | ForEach-Object { "$obj\$_.obj" }) + "$obj\app.res" + $libs)

    if ($Tests) {
        Invoke-Tool cl ($cl + '/I.' + "$root\tests\trimtest.cpp")
        Invoke-Tool link ($link + @('/SUBSYSTEM:CONSOLE', "/OUT:$obj\trimtest.exe") + ($engine | ForEach-Object { "$obj\$_.obj" }) + "$obj\trimtest.obj" + $libs + 'psapi.lib')
    }
}
finally { Pop-Location }

# The build folder is runnable too.
New-Item -ItemType Directory -Force "$obj\lib" | Out-Null
$dlls.Values | ForEach-Object { Copy-Item "$ff\bin\$_" "$obj\lib\" -Force }
Write-Host "Built $obj\Trimmer.exe ($([math]::Round((Get-Item "$obj\Trimmer.exe").Length / 1KB)) KB)"
if ($NoPackage) { return }

# --- portable release
$dist = "$root\dist\Trimmer"
if (Test-Path "$root\dist") { Remove-Item "$root\dist" -Recurse -Force }
New-Item -ItemType Directory -Force "$dist\lib" | Out-Null
Copy-Item "$obj\Trimmer.exe" $dist
$dlls.Values | ForEach-Object { Copy-Item "$ff\bin\$_" "$dist\lib\" }
Copy-Item "$root\README.md" "$dist\README.txt"
Copy-Item "$root\licenses" $dist -Recurse
Copy-Item "$root\LICENSE" "$dist\licenses\Trimmer-MIT.txt"
Compress-Archive -Path $dist -DestinationPath "$root\dist\Trimmer-1.0-win-x64.zip" -CompressionLevel Optimal
Get-ChildItem $dist -Recurse -File | Measure-Object Length -Sum | ForEach-Object { Write-Host ("Portable folder: {0:N1} MB in {1} files" -f ($_.Sum / 1MB), $_.Count) }
Write-Host ("Zip: {0:N1} MB" -f ((Get-Item "$root\dist\Trimmer-1.0-win-x64.zip").Length / 1MB))
