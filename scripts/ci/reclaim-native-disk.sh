#!/usr/bin/env bash
set -euo pipefail

# GitHub-hosted Linux only. Never delete developer-machine toolchains.
[[ "${GITHUB_ACTIONS:-}" == true && "${RUNNER_OS:-}" == Linux && "${RUNNER_ENVIRONMENT:-}" == github-hosted ]]
workspace="${GITHUB_WORKSPACE:?Missing runner workspace}"
minimum_gib="${1:?Minimum free GiB required}"
[[ "$minimum_gib" =~ ^[1-9][0-9]*$ ]]
free_kib() {
  df -Pk "$workspace" | awk 'END { print $4 }'
}
minimum_kib=$(( minimum_gib * 1024 * 1024 ))
available="$(free_kib)"
[[ "$available" =~ ^[0-9]+$ ]]
df -h "$workspace"
if (( available >= minimum_kib )); then
  echo "Native build already has at least ${minimum_gib} GiB free; skipping unrelated toolchain removal."
  exit 0
fi
sudo rm -rf /usr/share/dotnet /usr/local/lib/android /opt/ghc \
  /opt/hostedtoolcache/CodeQL
df -h "$workspace"
# Preserve the previous full cleanup fallback. The actual build/pack step
# still fails normally on insufficient space; do not fail solely on this
# conservative planning threshold after all safe cleanup has been done.
