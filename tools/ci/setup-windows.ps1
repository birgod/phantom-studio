# Prepares a windows-2025 runner to build and test: the pinned Python tools,
# ccache, the Conan profile, and the MSVC environment.
#
#   pwsh tools/ci/setup-windows.ps1 [tools dir]     default: $env:RUNNER_TEMP\ph-ci
#
# Writes the MSVC environment and PATH to $GITHUB_ENV, so every later step
# compiles with cl from whatever shell it runs in.
param([string]$ToolsDir = (Join-Path $env:RUNNER_TEMP "ph-ci"))
$ErrorActionPreference = "Stop"
$PSNativeCommandUseErrorActionPreference = $true
$Here = $PSScriptRoot

function Get-Verified([string]$Url, [string]$Sha256, [string]$Destination) {
    Invoke-WebRequest -Uri $Url -OutFile $Destination
    $actual = (Get-FileHash -Algorithm SHA256 $Destination).Hash
    if ($actual -ne $Sha256) { throw "$Url`: sha256 $actual, expected $Sha256" }
}

New-Item -ItemType Directory -Force -Path $ToolsDir | Out-Null
python -m venv (Join-Path $ToolsDir "venv")
$Scripts = Join-Path $ToolsDir "venv\Scripts"
& (Join-Path $Scripts "python.exe") -m pip install -q -r (Join-Path $Here "requirements.txt")

# ccache 4.6 or later compiles with MSVC; none comes with the image.
$CcacheVersion = "4.14.4"
$CcacheDir = Join-Path $ToolsDir "ccache-$CcacheVersion-windows-x86_64"
if (-not (Test-Path (Join-Path $CcacheDir "ccache.exe"))) {
    $zip = Join-Path $ToolsDir "ccache.zip"
    Get-Verified "https://github.com/ccache/ccache/releases/download/v$CcacheVersion/ccache-$CcacheVersion-windows-x86_64.zip" `
        "E3084BD3660319DD27D561EDB95E33A926B11CA1617985EA50ED8A2EC24FE80E" $zip
    Expand-Archive -Force $zip $ToolsDir
    Remove-Item $zip
}

# FFmpeg's headers and DLLs: libavbridge loads FFmpeg at run time where Media
# Foundation cannot read a stream (Hap), and is compiled against its headers.
$FfmpegVersion = "9.1"
$FfmpegDir = Join-Path $ToolsDir "ffmpeg-$FfmpegVersion-full_build-shared"
if (-not (Test-Path (Join-Path $FfmpegDir "include\libavformat\avformat.h"))) {
    $archive = Join-Path $ToolsDir "ffmpeg.7z"
    Get-Verified "https://github.com/GyanD/codexffmpeg/releases/download/$FfmpegVersion/ffmpeg-$FfmpegVersion-full_build-shared.7z" `
        "6BC6F09CD4379ED914489728044C1E0115861A9D47F7A1C07D71B8BEC02708D7" $archive
    # Windows' own tar is bsdtar, which reads .7z.
    & (Join-Path $env:SystemRoot "System32\tar.exe") -xf $archive -C $ToolsDir
    Remove-Item $archive
}

# The build runs `conan install` with no profile, so CI's is the default.
$ConanHome = (& (Join-Path $Scripts "conan.exe") config home).Trim()
New-Item -ItemType Directory -Force -Path (Join-Path $ConanHome "profiles") | Out-Null
Copy-Item (Join-Path $Here "conan\windows") (Join-Path $ConanHome "profiles\default")

# The x64 MSVC environment, as vcvars64.bat leaves it.
$vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
$vcvars = Join-Path $vs "VC\Auxiliary\Build\vcvars64.bat"
$environment = @{}
foreach ($line in (cmd /c "`"$vcvars`" >nul && set")) {
    if ($line -match '^([^=]+)=(.*)$') { $environment[$Matches[1]] = $Matches[2] }
}
if (-not $environment.ContainsKey("VCToolsInstallDir")) { throw "vcvars64.bat set up no MSVC" }
$environment["Path"] = (@($Scripts, $CcacheDir, (Join-Path $FfmpegDir "bin")) -join ";") + ";" + $environment["Path"]
$environment["FFMPEG_ROOT"] = $FfmpegDir
# ⚠️ With vcvars' VCINSTALLDIR set, rustc takes link.exe from PATH, and the
# bash steps put Git's usr\bin -- and its coreutils link.exe -- first. CMake
# found MSVC's at configure; cargo, run from the PhantomRust tests, must too.
$linker = Join-Path $environment["VCToolsInstallDir"] "bin\Hostx64\x64\link.exe"
if (-not (Test-Path $linker)) { throw "no MSVC link.exe at $linker" }
$environment["CARGO_TARGET_X86_64_PC_WINDOWS_MSVC_LINKER"] = $linker

# Only what vcvars changed: the runner refuses some of its own variables
# (NODE_OPTIONS) through GITHUB_ENV.
foreach ($name in $environment.Keys) {
    if ([Environment]::GetEnvironmentVariable($name) -eq $environment[$name]) { continue }
    if ($env:GITHUB_ENV) {
        "$name=$($environment[$name])" |
            Out-File -FilePath $env:GITHUB_ENV -Encoding utf8 -Append
    } else {
        Set-Item -Path "Env:$name" -Value $environment[$name]
    }
}
