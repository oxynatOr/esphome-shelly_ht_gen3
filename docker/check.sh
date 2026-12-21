#!/usr/bin/env bash
# All checks in Docker, in parallel. Windows: docker\check.ps1 does the same.
#
#   docker/check.sh                         everything
#   docker/check.sh config display_retry    only these targets (list: run-esphome-checks.sh)
#
#   UC8119         esphome-uc8119 checkout (default: next to this repository)
#   CACHE          volume name or absolute path for toolchains and build output
#   ESPHOME_IMAGE  image to use
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
UC8119="$(cd "${UC8119:-$ROOT/../esphome-uc8119}" && pwd)"
CACHE="${CACHE:-free-shelly-esphome-cache}"
ESPHOME_IMAGE="${ESPHOME_IMAGE:-ghcr.io/esphome/esphome:2026.12.0}"
# Git Bash on Windows: Docker needs Windows paths, and /src must not be converted
if command -v cygpath > /dev/null; then ROOT="$(cygpath -m "$ROOT")"; UC8119="$(cygpath -m "$UC8119")"; fi
export MSYS_NO_PATHCONV=1
exec docker run --rm -v "$ROOT:/src:ro" -v "$UC8119:/uc:ro" -v "$CACHE:/cache" \
  --entrypoint sh "$ESPHOME_IMAGE" /src/docker/run-esphome-checks.sh "$@"
