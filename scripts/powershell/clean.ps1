Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$repoRoot = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
Set-Location $repoRoot

$buildDir = Join-Path $repoRoot 'build'
if (Test-Path $buildDir) {
    Remove-Item -Recurse -Force $buildDir
    Write-Host "[clean] Removed: $buildDir"
} else {
    Write-Host '[clean] Nothing to do.'
}