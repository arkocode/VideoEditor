param(
    [Parameter(Mandatory)] [string] $QtRoot,
    [Parameter(Mandatory)] [string] $FfmpegBin,
    [string] $MltSdk,
    [string] $CMake = 'cmake.exe',
    [string] $Generator = 'Visual Studio 18 2026',
    [ValidateSet('Debug', 'Release')] [string[]] $Configurations = @('Debug', 'Release'),
    [string] $MediaAssets
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
if (!$MltSdk) { $MltSdk = Join-Path $root '.deps/mlt' }
$QtRoot = (Resolve-Path -LiteralPath $QtRoot).ProviderPath
$MltSdk = (Resolve-Path -LiteralPath $MltSdk).ProviderPath
$FfmpegBin = (Resolve-Path -LiteralPath $FfmpegBin).ProviderPath
$ffmpeg = Join-Path $FfmpegBin 'ffmpeg.exe'
$runId = [guid]::NewGuid().ToString('N').Substring(0,8)
$checkRoot = Join-Path $root '.build/checks'
$output = (New-Item -ItemType Directory -Force -Path (Join-Path $checkRoot "results-$runId")).FullName

function Invoke-Check([string] $Command, [string[]] $Arguments) {
    & $Command @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$Command exited with code $LASTEXITCODE." }
}

$red = Join-Path $output 'red.mp4'
$blue = Join-Path $output 'blue.mp4'
$hdr = Join-Path $output 'hdr.mkv'
foreach ($fixture in @(@{Color='red'; Tone=440; File=$red}, @{Color='blue'; Tone=880; File=$blue})) {
    Invoke-Check $ffmpeg @('-v','error','-f','lavfi','-i',"color=$($fixture.Color):size=320x180:rate=25:duration=2",
        '-f','lavfi','-i',"sine=frequency=$($fixture.Tone):sample_rate=48000:duration=2",
        '-c:v','libopenh264','-threads','2','-pix_fmt','yuv420p','-c:a','aac',$fixture.File)
}
Invoke-Check $ffmpeg @('-v','error','-f','lavfi','-i','testsrc2=size=320x180:rate=25:duration=0.8',
    '-c:v','ffv1','-threads','2','-pix_fmt','yuv420p10le','-color_primaries','bt2020','-color_trc','smpte2084','-colorspace','bt2020nc',$hdr)

$environment = @{
    PATH = "$(Join-Path $QtRoot 'bin');$env:PATH"
    QT_QPA_PLATFORM = 'offscreen'
    SDL_AUDIODRIVER = 'dummy'
    VIDEO_EDITOR_FFMPEG_DIR = $FfmpegBin
    VIDEO_EDITOR_TEST_HDR = $hdr
}
$previous = @{}
foreach ($key in $environment.Keys) {
    $previous[$key] = [Environment]::GetEnvironmentVariable($key)
    [Environment]::SetEnvironmentVariable($key, $environment[$key])
}
try {
    foreach ($configuration in $Configurations) {
        foreach ($suite in 'timeline-check','engine-smoke','workspace-check') {
            $build = Join-Path $checkRoot $suite
            $options = @('-S',(Join-Path $PSScriptRoot $suite),'-B',$build,'-G',$Generator,'-A','x64',"-DQt6_ROOT=$QtRoot")
            if ($suite -ne 'timeline-check') { $options += @("-DMlt7_DIR=$MltSdk/lib/cmake/Mlt7", "-DMLT_PTHREAD_INCLUDE_DIR=$MltSdk/include") }
            Invoke-Check $CMake $options
            Invoke-Check $CMake @('--build',$build,'--config',$configuration,'--parallel','3')
            if ($suite -ne 'timeline-check') {
                $runtime = Join-Path $build $configuration
                New-Item -ItemType Directory -Force -Path (Join-Path $runtime 'lib'),(Join-Path $runtime 'share') | Out-Null
                Get-ChildItem -LiteralPath $MltSdk -Filter '*.dll' -File | Copy-Item -Destination $runtime
                Copy-Item -LiteralPath (Join-Path $MltSdk 'lib/mlt') -Destination (Join-Path $runtime 'lib') -Recurse -Force
                Copy-Item -LiteralPath (Join-Path $MltSdk 'share/mlt') -Destination (Join-Path $runtime 'share') -Recurse -Force
            }
        }
        $results = (New-Item -ItemType Directory -Path (Join-Path $output $configuration)).FullName
        Invoke-Check (Join-Path $checkRoot "timeline-check/$configuration/TimelineProjectCheck.exe") @()
        Invoke-Check (Join-Path $checkRoot "engine-smoke/$configuration/VideoEditorEngineSmoke.exe") @($red,$blue,(Join-Path $results 'engine.mp4'))
        $workspace = Join-Path $checkRoot "workspace-check/$configuration/VideoEditorWorkspaceCheck.exe"
        $scenarios = [ordered]@{'group-export'='mp4'; roadmap='mp4'; features='mp4'; projects='mp4'; tracks='mp4'; fit='mkv'; fill='webm'}
        foreach ($scenario in $scenarios.Keys) {
            Invoke-Check $workspace @($red,$blue,(Join-Path $results "$scenario-$runId.$($scenarios[$scenario])"),$scenario)
        }
        if ($MediaAssets) {
            Invoke-Check (Join-Path $checkRoot "workspace-check/$configuration/VideoEditorAssetCheck.exe") @(
                (Resolve-Path -LiteralPath $MediaAssets).ProviderPath, (Join-Path $results 'assets'))
        }
    }
} finally {
    foreach ($key in $previous.Keys) { [Environment]::SetEnvironmentVariable($key, $previous[$key]) }
}
Write-Output "Checks passed. Outputs: $output"
