# ESPHome config/compile checks and the simulated display test in Docker. The checkouts are mounted read-only, toolchains and build output
# live in the named volume $CacheVolume, so the second run is fast.
# Usage: docker\check.ps1 [-SkipCompile] [-Targets config,display_retry] [-Uc8119 <path to esphome-uc8119 checkout>]
# -SkipCompile skips the firmware builds. The targets are listed in run-esphome-checks.sh.
param([switch]$SkipCompile, [string[]]$Targets = @(), [string]$Uc8119 = '', [string]$EsphomeImage = 'ghcr.io/esphome/esphome:2026.12.0', [string]$CacheVolume = 'free-shelly-esphome-cache')
$ErrorActionPreference = 'Stop'
docker info *> $null
if ($LASTEXITCODE -ne 0) { Write-Error 'Docker is not running. Start Docker Desktop and run this again.'; exit 1 }
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
if (-not $Uc8119) { $Uc8119 = (Resolve-Path (Join-Path $root '..\esphome-uc8119')).Path }
$env:MSYS_NO_PATHCONV = '1'
if ($SkipCompile -and -not $Targets) { $Targets = @('config', 'display_retry') }
docker run --rm -v "${root}:/src:ro" -v "${Uc8119}:/uc:ro" -v "${CacheVolume}:/cache" --entrypoint sh $EsphomeImage /src/docker/run-esphome-checks.sh @Targets
exit $LASTEXITCODE
