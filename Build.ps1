[CmdletBinding()]
param(
    [ValidateSet('Debug', 'Release')]
    [string]$Configuration = 'Debug',
    [ValidateSet('x64', 'x86')]
    [string]$Platform = 'x64'
)

$ErrorActionPreference = 'Stop'
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path -LiteralPath $vswhere)) {
    throw 'Install Visual Studio with the Desktop development with C++ workload.'
}
$devenv = & $vswhere -latest -version '[18.0,)' -products '*' `
    -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -find 'Common7\IDE\devenv.com'
if (-not $devenv) {
    throw 'Visual Studio 2026 or newer with the Desktop development with C++ workload is required.'
}
& $devenv (Join-Path $PSScriptRoot 'clipcmd.slnx') /Build "$Configuration|$Platform"
exit $LASTEXITCODE
