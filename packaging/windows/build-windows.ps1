<#
.SYNOPSIS
Builds, tests and packages TView for Windows.

.DESCRIPTION
Needs Visual Studio 2022 with C++, CMake, vcpkg and Inno Setup 6. Installs wxWidgets and the image
libraries with vcpkg (libheif with its decoders only: libde265 for HEIC and dav1d for AVIF, without
the GPL x265 encoder), builds Release, runs the tests, stages the app with its DLLs through
`cmake --install`, and compiles the installer into the build folder.

.EXAMPLE
packaging\windows\build-windows.ps1 -Vcpkg C:\vcpkg
#>
param(
    [string]$Vcpkg = $env:VCPKG_ROOT,
    [string]$BuildDir = 'build-windows',
    [string]$Triplet = 'x64-windows',
    [switch]$SkipTests,
    [switch]$SkipInstaller
)
$ErrorActionPreference = 'Stop'

# Runs a program and stops on a non-zero exit code. A simple function, so that arguments such as -S
# reach the program instead of PowerShell's parameter binding.
function Invoke-Native {
    $program, $rest = $args
    & $program @rest
    if ($LASTEXITCODE -ne 0) { throw "$program exited with $LASTEXITCODE" }
}

$source = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
Set-Location $source
if (-not [System.IO.Path]::IsPathRooted($BuildDir)) { $BuildDir = Join-Path $source $BuildDir }
if (-not $Vcpkg) { $Vcpkg = $env:VCPKG_INSTALLATION_ROOT }
if (-not $Vcpkg) { throw 'Pass -Vcpkg or set VCPKG_ROOT.' }
$version = (Select-String -Path CMakeLists.txt -Pattern 'project\(TView VERSION ([0-9.]+)').Matches[0].Groups[1].Value

if ($env:VCPKG_DEFAULT_BINARY_CACHE) { New-Item -ItemType Directory -Force $env:VCPKG_DEFAULT_BINARY_CACHE | Out-Null }
$vcpkgExe = Join-Path $Vcpkg 'vcpkg.exe'
Invoke-Native $vcpkgExe install --triplet $Triplet `
    wxwidgets libarchive libjpeg-turbo tiff libwebp lcms libraw zlib 'libheif[core,libde265,dav1d]'

Invoke-Native cmake -S $source -B $BuildDir -A x64 `
    "-DCMAKE_TOOLCHAIN_FILE=$Vcpkg\scripts\buildsystems\vcpkg.cmake" `
    "-DVCPKG_TARGET_TRIPLET=$Triplet"
Invoke-Native cmake --build $BuildDir --config Release --parallel

if (-not $SkipTests) {
    Invoke-Native ctest --test-dir $BuildDir -C Release --output-on-failure
}

$stage = Join-Path $BuildDir 'stage'
if (Test-Path $stage) { Remove-Item -Recurse -Force $stage }
Invoke-Native cmake --install $BuildDir --config Release --prefix $stage
if (-not (Test-Path (Join-Path $stage 'TView.exe'))) { throw 'TView.exe was not staged.' }
if (-not (Get-ChildItem $stage -Filter 'wx*core*.dll')) { throw 'The wxWidgets DLLs were not staged.' }
if (Get-ChildItem $stage -Filter '*x265*.dll') { throw 'The GPL x265 encoder was bundled.' }

if (-not $SkipInstaller) {
    $iscc = Get-Command iscc.exe -ErrorAction SilentlyContinue
    $isccPath = if ($iscc) { $iscc.Source } else { Join-Path ${env:ProgramFiles(x86)} 'Inno Setup 6\ISCC.exe' }
    if (-not (Test-Path $isccPath)) { throw 'Inno Setup 6 (ISCC.exe) was not found.' }
    Invoke-Native $isccPath "/DAppVersion=$version" "/DSourceDir=$stage" "/DOutputDir=$BuildDir" `
        (Join-Path $PSScriptRoot 'tview.iss')
    Write-Host (Join-Path $BuildDir "TView-$version-Setup.exe")
}
