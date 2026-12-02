param(
    [Parameter(Mandatory)] [string] $Vcpkg,
    [string] $CMake = 'cmake.exe',
    [string] $Generator = 'Visual Studio 18 2026',
    [string] $Work,
    [string] $Sdk,
    [string] $VcpkgInstallRoot
)

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$root = Split-Path -Parent $PSScriptRoot
if (!$Work) { $Work = Join-Path $root '.deps/build-mlt' }
if (!$Sdk) { $Sdk = Join-Path $root '.deps/mlt' }
if (Test-Path -LiteralPath $Sdk) { throw 'Choose an empty SDK destination.' }
$Work = (New-Item -ItemType Directory -Path $Work -Force).FullName
$Sdk = [IO.Path]::GetFullPath($Sdk)

function Get-Archive([string] $Name, [string] $Url, [string] $Sha256, [string] $Folder) {
    $archive = Join-Path $Work "$Name.zip"
    if (!(Test-Path -LiteralPath $archive)) {
        $download = "$archive.download"
        try {
            Invoke-WebRequest -UseBasicParsing -Uri $Url -OutFile $download
            if ((Get-FileHash -LiteralPath $download).Hash -ne $Sha256) { throw "Checksum mismatch for $Name." }
            Move-Item -LiteralPath $download -Destination $archive
        } finally {
            if (Test-Path -LiteralPath $download) { Remove-Item -LiteralPath $download }
        }
    }
    if ((Get-FileHash -LiteralPath $archive).Hash -ne $Sha256) { throw "Checksum mismatch for $archive." }
    $unpacked = Join-Path $Work "$Name-source"
    if (!(Test-Path -LiteralPath (Join-Path $unpacked $Folder))) { Expand-Archive -LiteralPath $archive -DestinationPath $unpacked -Force }
    return (Join-Path $unpacked $Folder)
}

function Invoke-Tool([string] $Command, [string[]] $Arguments) {
    & $Command @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$Command exited with code $LASTEXITCODE." }
}

$mlt = Get-Archive 'mlt' 'https://github.com/mltframework/mlt/archive/refs/tags/v7.42.0.zip' `
    '37BFF09076B47A45E5AE83C88FD973E8090A0509E379CC00E2E281715C3BEF77' 'mlt-7.42.0'
$sdl = Get-Archive 'sdl' 'https://github.com/libsdl-org/SDL/releases/download/release-2.32.10/SDL2-devel-2.32.10-VC.zip' `
    'AF347939395A58B365846AAEA27391E69F9EC9D4DD650D6AC40802159B418A6E' 'SDL2-2.32.10'
$ffmpegVersion = 'ffmpeg-n8.1.3-1004-g8524289d26-win64-lgpl-shared-8.1'
$ffmpeg = Get-Archive 'ffmpeg' "https://github.com/FFmpeg-Builds/FFmpeg-Builds/releases/download/autobuild-2026-11-28-13-45/$ffmpegVersion.zip" `
    '2E38BA854A985C50A7AA75DDFF5A7390FB5EADB541854A5E70636ECCFDBFDCD3' $ffmpegVersion

if (!$VcpkgInstallRoot) {
    $VcpkgInstallRoot = Join-Path $Work 'vcpkg-installed'
    Invoke-Tool $Vcpkg @('install', '--triplet=x64-windows', "--x-manifest-root=$PSScriptRoot", "--x-install-root=$VcpkgInstallRoot")
} else {
    $VcpkgInstallRoot = (Resolve-Path -LiteralPath $VcpkgInstallRoot).ProviderPath
}
$packages = Join-Path $VcpkgInstallRoot 'x64-windows'
$pkgconf = (Get-ChildItem -LiteralPath (Join-Path $packages 'tools/pkgconf') -Filter 'pkgconf.exe' -File | Select-Object -First 1).FullName
$build = Join-Path $Work 'build'
$disabled = 'DECKLINK','FREI0R','GDK','GLAXNIMATE_QT6','JACKRACK','KDENLIVE','MOVIT','NDI',
    'NORMALIZE','OLDFILM','OPENCV','OPENFX','PLACEBO','PLUS','PLUSGPL','QT6','RESAMPLE','RNNOISE',
    'RTAUDIO','RUBBERBAND','SDL1','SOX','SPATIALAUDIO','VIDSTAB','VORBIS','XINE','XML'
$options = $disabled | ForEach-Object { "-DMOD_$_=OFF" }
Invoke-Tool $CMake (@('-S', $mlt, '-B', $build, '-G', $Generator, '-A', 'x64',
    "-DCMAKE_PREFIX_PATH=$packages;$ffmpeg;$sdl", "-DCMAKE_INSTALL_PREFIX=$Sdk", "-DPKG_CONFIG_EXECUTABLE=$pkgconf",
    "-DCMAKE_C_STANDARD_INCLUDE_DIRECTORIES=$packages/include",
    "-D_VCPKG_INSTALLED_DIR=$VcpkgInstallRoot", '-DVCPKG_TARGET_TRIPLET=x64-windows',
    '-DMOD_AVFORMAT=ON', '-DMOD_SDL2=ON', '-DUSE_AVDEVICE=OFF', '-DBUILD_TESTING=OFF', '-DCLANG_FORMAT=OFF',
    '-DGPL=OFF', '-DGPL3=OFF') + $options)
Invoke-Tool $CMake @('--build', $build, '--config', 'Release', '--parallel', '4')
Invoke-Tool $CMake @('--install', $build, '--config', 'Release')

Get-ChildItem -LiteralPath (Join-Path $ffmpeg 'bin') -Filter '*.dll' -File | Copy-Item -Destination $Sdk
foreach ($file in 'dl.dll','iconv-2.dll','charset-1.dll','pthreadVC3.dll') {
    Copy-Item -LiteralPath (Join-Path $packages "bin/$file") -Destination $Sdk
}
Copy-Item -LiteralPath (Join-Path $sdl 'lib/x64/SDL2.dll') -Destination $Sdk
foreach ($file in 'pthread.h','sched.h','semaphore.h','_ptw32.h') {
    Copy-Item -LiteralPath (Join-Path $packages "include/$file") -Destination (Join-Path $Sdk 'include')
}
$notices = (New-Item -ItemType Directory -Path (Join-Path $Sdk 'licenses')).FullName
Copy-Item -LiteralPath (Join-Path $mlt 'COPYING') -Destination (Join-Path $notices 'MLT-LGPL-2.1.txt')
Copy-Item -LiteralPath (Join-Path $sdl 'LICENSE.txt') -Destination (Join-Path $notices 'SDL2.txt')
Copy-Item -LiteralPath (Join-Path $ffmpeg 'LICENSE.txt') -Destination (Join-Path $notices 'FFmpeg-LGPL-3.txt')
foreach ($package in 'dirent','dlfcn-win32','libiconv','pthreads') {
    Copy-Item -LiteralPath (Join-Path $packages "share/$package/copyright") -Destination (Join-Path $notices "$package.txt")
}
Write-Output "MLT SDK: $Sdk"
Write-Output "FFmpeg tools: $(Join-Path $ffmpeg 'bin')"
