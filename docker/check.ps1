# ESPHome config/compile checks in Docker. The checkouts are mounted read-only, toolchains and build output
# live in the named volume $CacheVolume, so the second run is fast.
# Usage: docker\check.ps1 [-SkipCompile] [-Uc8119 <path to esphome-uc8119 checkout>]
param([switch]$SkipCompile, [string]$Uc8119 = '', [string]$EsphomeImage = 'ghcr.io/esphome/esphome:2026.12.0', [string]$CacheVolume = 'free-shelly-esphome-cache')
$ErrorActionPreference = 'Stop'
docker info *> $null
if ($LASTEXITCODE -ne 0) { Write-Error 'Docker is not running. Start Docker Desktop and run this again.'; exit 1 }
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
if (-not $Uc8119) { $Uc8119 = (Resolve-Path (Join-Path $root '..\esphome-uc8119')).Path }
$env:MSYS_NO_PATHCONV = '1'
docker run --rm -v "${root}:/src:ro" -v "${Uc8119}:/uc:ro" -v "${CacheVolume}:/cache" -e "SKIP_COMPILE=$([int]$SkipCompile.IsPresent)" --entrypoint sh $EsphomeImage /src/docker/run-esphome-checks.sh
exit $LASTEXITCODE
