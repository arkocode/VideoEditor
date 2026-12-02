param(
    [Parameter(Mandatory)] [string] $Version,
    [string] $Payload,
    [string] $Output,
    [string] $Iscc = (Join-Path ${env:ProgramFiles(x86)} 'Inno Setup 6/ISCC.exe')
)

$ErrorActionPreference = 'Stop'
if (!$Payload) { $Payload = Join-Path $PSScriptRoot 'dist/VideoEditor-x64' }
if (!$Output) { $Output = Join-Path $PSScriptRoot 'dist' }
if ($Version -notmatch '^\d+\.\d+\.\d+$') { throw 'Use a numeric version such as 0.1.0.' }
$payloadDir = (Resolve-Path -LiteralPath $Payload).ProviderPath
if (!(Test-Path -LiteralPath (Join-Path $payloadDir 'VideoEditor.exe') -PathType Leaf)) {
    throw 'Build the portable payload with package-release.ps1 first.'
}
if (!(Test-Path -LiteralPath $Iscc -PathType Leaf)) { throw 'Supply the path to the Inno Setup 6 compiler with -Iscc.' }
$outputDir = (New-Item -ItemType Directory -Path $Output -Force).FullName
if ($outputDir.Equals($payloadDir, [StringComparison]::OrdinalIgnoreCase) -or
    $outputDir.StartsWith($payloadDir + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase)) {
    throw 'The output directory must be outside the installer payload.'
}
$installer = Join-Path $outputDir "VideoEditor-$Version-windows-x64-setup.exe"
if (Test-Path -LiteralPath $installer) { throw "Installer already exists: $installer" }
& $Iscc "/DAppVersion=$Version" "/DPayloadDir=$payloadDir" "/DReleaseDir=$outputDir" (Join-Path $PSScriptRoot 'installer/VideoEditor.iss')
if ($LASTEXITCODE -ne 0 -or !(Test-Path -LiteralPath $installer)) { throw 'Inno Setup compilation failed.' }
Write-Output "Built $installer"
