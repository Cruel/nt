#!/usr/bin/env bash
# Sequential Web qualification for #741. Run only when implementation is
# complete. Requires configured Linux Debug, Web Debug and Web preview trees.
# Does not run the unrelated full native/editor suites or alter the checkout.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
revision="$(git rev-parse HEAD)"
debug="$(realpath -m "${NOVELTEA_PHASE3_DEBUG_BUILD:-build/issue-694-linux}")"
web="$(realpath -m "${NOVELTEA_PHASE3_WEB_BUILD:-build/web-debug}")"
preview="$(realpath -m "${NOVELTEA_PHASE3_PREVIEW_BUILD:-build/web-editor-preview}")"
report="$(realpath -m "${NOVELTEA_PHASE3_WEB_REPORT:-build/reports/spatial-phase3-web-$revision}")"
cli="$debug/tools/editor_tool/native-cli/noveltea"
worker="$debug/tools/editor_tool/native-cli/noveltea-engine-worker"
player="$debug/apps/player/noveltea-player"
preparation="$debug/tools/editor_tool/noveltea-focused-preparation-certify"
[[ $# -eq 0 ]] || { echo "Configure build/report directories through NOVELTEA_PHASE3_*" >&2; exit 2; }
check_revision() {
    [[ "$(git rev-parse HEAD)" == "$revision" && -z "$(git status --porcelain)" ]] ||
        { echo "Qualification requires an unchanged clean checkout at $revision" >&2; exit 1; }
}
check_revision
for tree in "$debug" "$web" "$preview"; do
    [[ -f "$tree/CMakeCache.txt" ]] || { echo "Configure $tree first" >&2; exit 1; }
done
grep -Fxq 'CMAKE_BUILD_TYPE:STRING=Debug' "$debug/CMakeCache.txt"
grep -Fxq 'CMAKE_BUILD_TYPE:STRING=Debug' "$web/CMakeCache.txt"
grep -Fxq 'NOVELTEA_BUILD_EDITOR_PREVIEW:BOOL=ON' "$preview/CMakeCache.txt"
[[ ! -e "$report" ]] || { echo "Use a fresh report directory: $report" >&2; exit 1; }
mkdir -p "$report"
printf '%s\n' "$revision" > "$report/revision.txt"
log() {
    local name="$1"; shift
    printf '\n=== %s ===\n' "$name"
    "$@" 2>&1 | tee "$report/$name.log"
    check_revision
}
# Honor CMAKE_BUILD_PARALLEL_LEVEL from the environment. Never overlap builds.
log native-targets cmake --build "$debug" --target noveltea-stage-engine-worker \
    noveltea-player noveltea-focused-preparation-certify
unset NOVELTEA_ENGINE_WORKER
sha256sum "$cli" "$worker" "$player" "$preparation" > "$report/native-binaries.sha256"
log package python3 scripts/spatial-reference-fixtures.py package --fixture d-textures \
    --output "$report/fixtures" --cli "$cli"
log package-readback python3 scripts/spatial-reference-fixtures.py readback --fixture d-textures \
    --output "$report/fixtures"
log player-capture xvfb-run -a python3 scripts/spatial-reference-fixtures.py capture \
    --fixture d-textures --output "$report/fixtures" --player "$player"
log player-verify python3 scripts/spatial-reference-fixtures.py verify --fixture d-textures \
    --output "$report/fixtures"
if [[ -z "${EMSDK:-}" && -f "$HOME/dev/emsdk/emsdk_env.sh" ]]; then
    set +u
    source "$HOME/dev/emsdk/emsdk_env.sh"
    set -u
fi
log web-player cmake --build "$web" --target noveltea-player
log web-policy cmake --build "$web" --target cxx-policy
log web-preview cmake --build "$preview" --target noveltea-editor-preview
sha256sum "$web/apps/player"/player.{html,js,wasm,data} > "$report/web-player-binaries.sha256"
find "$preview/apps/editor_preview" -maxdepth 1 -type f \
    \( -name '*.wasm' -o -name '*.js' -o -name '*.html' -o -name '*.data' \) \
    -print0 | sort -z | xargs -0 -r sha256sum > "$report/web-preview-binaries.sha256"
test -s "$report/web-preview-binaries.sha256"
log parity xvfb-run -a python3 tests/native_cli/spatial_reference_d_wasm.py \
    --cli "$cli" --worker "$worker" --preparation "$preparation" \
    --web "$preview/apps/editor_preview" --output "$report/parity" \
    --player-fixture-dir "$report/fixtures/d-textures" --web-player-build "$web"
sha256sum -c "$report/native-binaries.sha256"
sha256sum -c "$report/web-player-binaries.sha256"
sha256sum -c "$report/web-preview-binaries.sha256"
check_revision
printf '%s\n' "$revision" > "$report/web.passed"
echo "Web qualification passed: $report"
