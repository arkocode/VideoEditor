param(
    [Parameter(Mandatory)] [string] $QtBin,
    [string] $FfmpegBin,
    [string] $MltSdk,
    [string] $Output,
    [string] $Executable,
    [string] $QtLicenses
)

$ErrorActionPreference = 'Stop'
if (!$MltSdk) { $MltSdk = Join-Path $PSScriptRoot '.deps/mlt' }
if (!$Output) { $Output = Join-Path $PSScriptRoot 'dist/VideoEditor-x64' }
$release = if ($Executable) { $Executable } else { Join-Path $PSScriptRoot '.build/app/Release/VideoEditor.exe' }
$deployQt = Join-Path $QtBin 'windeployqt.exe'
foreach ($required in $release, $deployQt, (Join-Path $MltSdk 'lib/mlt'), (Join-Path $MltSdk 'share/mlt')) {
    if (!(Test-Path -LiteralPath $required)) { throw "Required Release input is missing: $required" }
}
if (Test-Path -LiteralPath $Output) { throw 'Choose a new package directory.' }

$directory = (New-Item -ItemType Directory -Path $Output).FullName
$exe = Join-Path $directory 'VideoEditor.exe'
Copy-Item -LiteralPath $release -Destination $exe
& $deployQt --release --no-translations --compiler-runtime --no-opengl-sw --no-system-d3d-compiler `
    --exclude-plugins ffmpegmediaplugin --dir $directory $exe
if ($LASTEXITCODE) { throw 'Qt runtime deployment failed.' }

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
$redist = $env:VCToolsRedistDir
if (!$redist -and (Test-Path -LiteralPath $vswhere)) {
    $visualStudio = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if ($visualStudio) {
        $redist = (Get-ChildItem -LiteralPath (Join-Path $visualStudio 'VC/Redist/MSVC') -Directory |
            Where-Object Name -Match '^\d+\.' | Sort-Object Name -Descending | Select-Object -First 1).FullName
    }
}
if ($redist) {
    $crt = Get-ChildItem -LiteralPath (Join-Path $redist 'x64') -Directory -Filter 'Microsoft.VC*.CRT' | Select-Object -First 1
    if ($crt) {
        Get-ChildItem -LiteralPath $crt.FullName -Filter '*.dll' -File | Copy-Item -Destination $directory
    }
}
foreach ($required in 'vcruntime140.dll','vcruntime140_1.dll','msvcp140.dll') {
    if (!(Test-Path -LiteralPath (Join-Path $directory $required))) { throw "Could not bundle the Visual C++ runtime DLL $required." }
}

Get-ChildItem -LiteralPath $MltSdk -Filter '*.dll' -File | Copy-Item -Destination $directory
$pluginDirectory = (New-Item -ItemType Directory -Path (Join-Path $directory 'lib')).FullName
Copy-Item -LiteralPath (Join-Path $MltSdk 'lib/mlt') -Destination $pluginDirectory -Recurse
$share = (New-Item -ItemType Directory -Path (Join-Path $directory 'share')).FullName
Copy-Item -LiteralPath (Join-Path $MltSdk 'share/mlt') -Destination $share -Recurse

if ($FfmpegBin) {
    # Keep one copy of shared libraries. Refuse mixed FFmpeg builds with identical DLL names.
    foreach ($dll in (Get-ChildItem -LiteralPath $FfmpegBin -Filter '*.dll' -File)) {
        $other = Join-Path $directory $dll.Name
        if (Test-Path -LiteralPath $other) {
            if ((Get-FileHash -LiteralPath $dll.FullName).Hash -ne (Get-FileHash -LiteralPath $other).Hash) {
                throw "The FFmpeg CLI and MLT use different $($dll.Name) binaries. Supply the matching FFmpeg build."
            }
        } else {
            Copy-Item -LiteralPath $dll.FullName -Destination $directory
        }
    }
    foreach ($name in 'ffmpeg.exe','ffprobe.exe') {
        Copy-Item -LiteralPath (Join-Path $FfmpegBin $name) -Destination $directory
    }
    $notice = Join-Path (Split-Path (Resolve-Path -LiteralPath $FfmpegBin).ProviderPath) 'LICENSE.txt'
    if (Test-Path -LiteralPath $notice) {
        Copy-Item -LiteralPath $notice -Destination (Join-Path $directory 'FFmpeg-LICENSE.txt')
    }
}
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'README.md') -Destination $directory
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'THIRD_PARTY_NOTICES.md') -Destination $directory
$notices = (New-Item -ItemType Directory -Path (Join-Path $directory 'licenses')).FullName
Get-ChildItem -LiteralPath (Join-Path $PSScriptRoot 'licenses') -File | Copy-Item -Destination $notices
if (Test-Path -LiteralPath (Join-Path $MltSdk 'licenses')) {
    Get-ChildItem -LiteralPath (Join-Path $MltSdk 'licenses') -File | Copy-Item -Destination $notices
}
if ($QtLicenses) { Get-ChildItem -LiteralPath $QtLicenses -File | Copy-Item -Destination $notices }
$applicationLicense = Join-Path $PSScriptRoot 'LICENSE'
if (Test-Path -LiteralPath $applicationLicense -PathType Leaf) { Copy-Item -LiteralPath $applicationLicense -Destination $directory }

$previousPath = $env:PATH
$previousPlatform = $env:QT_QPA_PLATFORM
$previousPluginPath = $env:QT_PLUGIN_PATH
$previousPlatformPluginPath = $env:QT_QPA_PLATFORM_PLUGIN_PATH
try {
    $env:PATH = "$env:SystemRoot\System32;$env:SystemRoot"
    $env:QT_QPA_PLATFORM = 'windows'
    $env:QT_PLUGIN_PATH = $null
    $env:QT_QPA_PLATFORM_PLUGIN_PATH = $null
    $check = Start-Process -FilePath $exe -ArgumentList '--runtime-check' -WorkingDirectory $directory -WindowStyle Hidden -PassThru
    if (!$check.WaitForExit(30000)) {
        $check.Kill()
        throw 'The packaged runtime check did not exit within 30 seconds.'
    }
} finally {
    $env:PATH = $previousPath
    $env:QT_QPA_PLATFORM = $previousPlatform
    $env:QT_PLUGIN_PATH = $previousPluginPath
    $env:QT_QPA_PLATFORM_PLUGIN_PATH = $previousPlatformPluginPath
}
if ($check.ExitCode -ne 0) { throw "The packaged runtime check failed with exit code $($check.ExitCode)." }
Write-Output "Verified portable package at $directory"
