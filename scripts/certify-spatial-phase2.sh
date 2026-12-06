#!/usr/bin/env bash
# Sequential, fail-closed final certification of #687 on the matched Linux host.
# Usage: bash scripts/certify-spatial-phase2.sh [all|native|fixtures|web|editor|performance]
# Run from a clean, committed checkout. Do not run other builds/tests during
# performance. This script never edits tracked files or closes an issue.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
root="$PWD"
revision="$(git rev-parse HEAD)"
[[ -z "$(git status --porcelain)" ]] || { echo "Certification requires a clean checkout" >&2; exit 1; }
stage="${1:-all}"
case "$stage" in all|native|fixtures|web|editor|performance) ;; *) echo "Unknown stage: $stage" >&2; exit 2;; esac
[[ $# -le 1 ]] || exit 2
export VCPKG_ROOT="${VCPKG_ROOT:-$HOME/dev/vcpkg}"
export CMAKE_BUILD_PARALLEL_LEVEL="${CMAKE_BUILD_PARALLEL_LEVEL:-8}"
debug="$(realpath -m "${NOVELTEA_PHASE2_DEBUG_BUILD:-build/issue-694-linux}")"
release="$(realpath -m "${NOVELTEA_PHASE2_RELEASE_BUILD:-build/linux-release}")"
report="$(realpath -m "${NOVELTEA_PHASE2_REPORT:-build/reports/spatial-phase2-$revision}")"
cli="$root/build/cli/linux/noveltea"
ffmpeg="$root/build/cli/linux/tools/ffmpeg/bin/ffmpeg"
player="$debug/apps/player/noveltea-player"
addon="$root/build/native-authoring-host"
mkdir -p "$report"
if [[ -f "$report/revision.txt" && "$(cat "$report/revision.txt")" != "$revision" ]]; then
    echo "Report directory belongs to another revision" >&2; exit 1
fi
printf '%s\n' "$revision" > "$report/revision.txt"
native_report="$report"
native_revision="$revision"
# The Web sandbox stack fix does not change any of the previously qualified
# native binaries or fixtures. Keep their original revision and stamps intact.
if [[ -n "${NOVELTEA_PHASE2_WEB_FIX_BASE_REPORT:-}" ]]; then
    [[ "$stage" == web || "$stage" == editor || "$stage" == performance ]] || {
        echo "Web-only resume requires web, editor or performance stage" >&2; exit 1;
    }
    native_report="$(realpath "$NOVELTEA_PHASE2_WEB_FIX_BASE_REPORT")"
    native_revision="$(cat "$native_report/revision.txt")"
    [[ "$native_revision" != "$revision" ]] && git merge-base --is-ancestor "$native_revision" "$revision"
    git diff --quiet "$native_revision" "$revision" -- . \
        ':!apps/sandbox/CMakeLists.txt' ':!scripts/certify-spatial-phase2.sh' \
        ':!docs/architecture/certifications/spatial-phase2-certification.md' || {
        echo "Web-only resume rejected: other source changes" >&2; exit 1;
    }
    python3 - "$native_revision" <<'PY'
import pathlib, subprocess, sys
path = 'apps/sandbox/CMakeLists.txt'
old = subprocess.check_output(['git', 'show', f'{sys.argv[1]}:{path}'], text=True)
expected = old.replace('        -sALLOW_MEMORY_GROWTH=1\n',
    '        -sALLOW_MEMORY_GROWTH=1\n'
    '        # Match the player and editor preview\'s runtime initialization stack headroom.\n'
    '        -sSTACK_SIZE=131072\n', 1).replace(
    '    if(NOVELTEA_ENABLE_THREADS)\n',
    '    if(NOVELTEA_ENABLE_WEB_STACK_OVERFLOW_CHECK)\n'
    '        target_link_options(noveltea-sandbox PRIVATE -sSTACK_OVERFLOW_CHECK=2)\n'
    '    endif()\n'
    '    if(NOVELTEA_ENABLE_THREADS)\n', 1)
if old == expected or pathlib.Path(path).read_text() != expected:
    sys.exit('Web-only resume rejected: sandbox changes differ from the stack fix')
PY
    for prerequisite in native fixtures; do
        [[ "$(cat "$native_report/$prerequisite.passed")" == "$native_revision" ]]
    done
    sha256sum -c "$native_report/binaries.sha256"
    printf 'revision=%s\nreport=%s\n' "$native_revision" "$native_report" > "$report/native-fixture-provenance.txt"
    git diff "$native_revision" "$revision" -- apps/sandbox/CMakeLists.txt > "$report/web-only-source-delta.patch"
    if [[ -d "$report/fixtures" ]]; then
        echo "Resume report must not contain independent fixtures" >&2; exit 1
    fi
elif [[ -f "$report/native-fixture-provenance.txt" ]]; then
    echo "Set NOVELTEA_PHASE2_WEB_FIX_BASE_REPORT to resume this report" >&2; exit 1
fi
log() {
    local name="$1"; shift
    printf '\n=== %s ===\n' "$name"
    "$@" 2>&1 | tee "$report/$name.log"
}
run_stage() {
    local name="$1"
    if [[ "$stage" == all || "$stage" == "$name" ]]; then
        rm -f "$report/$name.passed"
        "$name"
        [[ "$(git rev-parse HEAD)" == "$revision" && -z "$(git status --porcelain)" ]]
        printf '%s\n' "$revision" > "$report/$name.passed"
    fi
}
require_stage() {
    local prerequisite_report="$report" prerequisite_revision="$revision"
    if [[ "$1" == native || "$1" == fixtures ]]; then
        prerequisite_report="$native_report"
        prerequisite_revision="$native_revision"
    fi
    [[ -f "$prerequisite_report/$1.passed" && "$(cat "$prerequisite_report/$1.passed")" == "$prerequisite_revision" ]] || {
        echo "Run the $1 stage for this revision/report first" >&2; exit 1;
    }
}
native() {
    log cli-build pnpm -C editor run noveltea:build
    if [[ ! -f "$debug/CMakeCache.txt" ]]; then
        log debug-configure cmake --preset linux-debug -B "$debug" \
            -DVCPKG_INSTALLED_DIR="$debug/vcpkg_installed" -DNOVELTEA_BUILD_BENCHMARK_APP=ON \
            -DNOVELTEA_NATIVE_CLI_BUILD_IDENTITY="git:$revision" \
            -DNOVELTEA_NATIVE_CLI_CERTIFY_FFMPEG="$ffmpeg"
    else
        log debug-configure cmake -S . -B "$debug" -DNOVELTEA_BUILD_BENCHMARK_APP=ON \
            -DNOVELTEA_NATIVE_CLI_BUILD_IDENTITY="git:$revision" \
            -DNOVELTEA_NATIVE_CLI_CERTIFY_FFMPEG="$ffmpeg"
    fi
    log debug-build cmake --build "$debug"
    log debug-cli-certify-build cmake --build "$debug" --target noveltea-cli-native-certify
    log policies cmake --build "$debug" --target cxx-policy module-boundary-policy \
        noveltea-schema-version-policy format-check
    # Preserve the representative Debug witnesses, but run the six expensive
    # certification entries exactly once against optimized artifacts.
    log debug-ctest xvfb-run -a python3 scripts/ci/linux-native-shards.py \
        --build "$debug" local regression
    log incremental-validation xvfb-run -a python3 tests/native_cli/incremental_validation_certification.py "$cli" "$root"
    log dependency-mutation xvfb-run -a python3 tests/native_cli/dependency_mutation_certification.py "$cli" "$root"
    log shader-validation-cache xvfb-run -a python3 tests/native_cli/shader_validation_cache.py "$cli" "$root/tests/projects/feature-lab"
    log portable-validation-cache xvfb-run -a python3 tests/native_cli/portable_validation_cache.py "$cli" "$root/tests/projects/feature-lab"
    log release-cli-certify-build cmake --build --preset linux-authoring-release --target noveltea-cli-native-certify
    log cli-command-certification build/linux-authoring-release/tools/editor_tool/noveltea-cli-native-certify "$root/tests/projects/feature-lab"
    log feature-lab-cold xvfb-run -a python3 tests/native_cli/feature_lab_cold.py \
        "$cli" "$root" "1.0.0:git:$revision" "$ffmpeg" "$player"
    if grep -F 'SKIP cold Feature Lab player smoke' "$report/feature-lab-cold.log"; then
        echo "Required cold Feature Lab player smoke was skipped" >&2; return 1
    fi
    log cli-closure ldd "$cli"
    if grep -Ei 'lib(SDL|GL|EGL|bgfx|RmlUi|vulkan|X11|wayland)' "$report/cli-closure.log"; then
        echo "Unexpected player-rendering dependency in CLI" >&2; return 1
    fi
    if [[ ! -f "$release/CMakeCache.txt" ]]; then
        log release-configure cmake --preset linux-release -B "$release" \
            -DVCPKG_INSTALLED_DIR="$release/vcpkg_installed"
    fi
    log release-build cmake --build "$release"
    grep -Fx 'NOVELTEA_ENABLE_EDITOR_VIEWPORT:BOOL=OFF' "$release/CMakeCache.txt" | tee "$report/release-viewport-cache.log"
    local release_player="$release/apps/player/noveltea-player"
    nm -C "$release_player" > "$report/release-nm.txt"
    if grep -E 'ViewportEditOverlay|viewport_edit' "$report/release-nm.txt"; then return 1; fi
    if grep -E 'SmokePointerEvent|SmokeStagePosition|SmokeRuntimeAction|queue_smoke_stage_position|set_smoke_gameplay_paused|arm_smoke_composition_signal_capture|replay_smoke_composition_signal|read_smoke_runtime_actions|smoke_observe|run_smoke_runtime_action' "$report/release-nm.txt"; then return 1; fi
    printf 'Both release symbol scans passed\n' | tee "$report/release-symbols.log"
    log release-devtools bash scripts/check-native-devtools-symbols.sh "$release_player" off
    sha256sum "$cli" "$player" "$release_player" > "$report/binaries.sha256"
}
fixtures() {
    require_stage native
    local out="$report/fixtures"
    # Preserve previous output rather than overwrite evidence.
    [[ ! -e "$out" ]] || { echo "Move previous $out aside before retrying fixtures" >&2; return 1; }
    log fixture-format "$cli" --no-daemon --project tests/projects/spatial-reference-c fmt --check
    log fixture-validation "$cli" --no-daemon --project tests/projects/spatial-reference-c validate
    log fixture-package python3 scripts/spatial-reference-fixtures.py package --fixture all --output "$out" --cli "$cli"
    log fixture-readback python3 scripts/spatial-reference-fixtures.py readback --fixture all --output "$out"
    log fixture-capture xvfb-run -a python3 scripts/spatial-reference-fixtures.py capture --fixture all --output "$out" --player "$player"
    log fixture-verify python3 scripts/spatial-reference-fixtures.py verify --fixture all --output "$out"
    log fixture-scrub xvfb-run -a python3 scripts/spatial-reference-fixtures.py scrub --fixture c-base \
        --output "$out" --scrub-runner "$debug/tests/noveltea_fixture_c_scrub_tests"
    for variant in b-motion c-motion-perf; do
        log "$variant-package" python3 scripts/spatial-reference-fixtures.py package --fixture "$variant" --output "$out" --cli "$cli"
        log "$variant-readback" python3 scripts/spatial-reference-fixtures.py readback --fixture "$variant" --output "$out"
        log "$variant-capture" xvfb-run -a python3 scripts/spatial-reference-fixtures.py capture --fixture "$variant" --output "$out" --player "$player"
        log "$variant-verify" python3 scripts/spatial-reference-fixtures.py verify --fixture "$variant" --output "$out"
    done
}
web() {
    require_stage fixtures
    if [[ -z "${EMSDK:-}" && -f "$HOME/dev/emsdk/emsdk_env.sh" ]]; then
        # emsdk's environment script is not nounset-safe.
        set +u
        source "$HOME/dev/emsdk/emsdk_env.sh"
        set -u
    fi
    log web-configure cmake --preset web-debug
    log web-build cmake --build --preset web-debug
    log web-policy cmake --build --preset web-debug --target cxx-policy
    log web-smoke xvfb-run -a pnpm run web:smoke:debug
    log web-package xvfb-run -a node scripts/web-player-package-smoke.mjs \
        --build-dir build/web-debug --package "$native_report/fixtures/b/fixture.ntpkg"
    log preview-configure cmake --preset web-editor-preview -DNOVELTEA_USE_LOCAL_RMLUI_BGFX=OFF
    log preview-build cmake --build --preset web-editor-preview --target noveltea-editor-preview
}
editor() {
    require_stage web
    log addon-build node editor/scripts/build-native-authoring-addon.mjs
    export NOVELTEA_AUTHORING_NODE_ADDON="$addon/noveltea-authoring-node.node"
    export NOVELTEA_CLI_PATH="$cli" NOVELTEA_NATIVE_CLI_BINARY="$cli"
    export NOVELTEA_ROOM_MAP_CERTIFY="$addon/noveltea-room-map-certify"
    export NOVELTEA_ROOM_SESSION_CERTIFY="$addon/noveltea-room-session-certify"
    export NOVELTEA_SCHEMA_CERTIFY="$addon/noveltea-schema-certify"
    export NOVELTEA_YAML_CERTIFY="$addon/noveltea-yaml-certify"
    log editor-check pnpm -C editor run check
    log editor-tests pnpm -C editor run test
    if git ls-files editor/src | grep -E '/(RoomEditSurface\.tsx|room-edit-(projection|animation|presentation|visibility|selection|navigation)\.ts)$'; then
        echo "Former Room browser renderer module remains" >&2; return 1
    fi
    if git grep -n roomResolution -- editor/src ':!editor/src/renderer/test' ':!*.test.ts' ':!*.test.tsx'; then
        echo "Production Room Resolution consumer remains" >&2; return 1
    fi
    log room-cutover xvfb-run -a editor/node_modules/.bin/electron \
        editor/scripts/certify-stage-transform-delta.cjs --no-sandbox --room-viewport-only
    log reference-b-extract python3 -m zipfile -e "$native_report/fixtures/b/fixture.ntpkg" "$report/editor-reference-b"
    log stage-cutover xvfb-run -a editor/node_modules/.bin/electron \
        editor/scripts/certify-stage-transform-delta.cjs --no-sandbox \
        build/web-editor-preview/apps/editor_preview "$report/editor-reference-b"
    log motion-pose xvfb-run -a editor/node_modules/.bin/electron \
        editor/scripts/certify-stage-transform-delta.cjs --no-sandbox --motion-pose-only \
        build/web-editor-preview/apps/editor_preview "$native_report/fixtures/b-motion/compiled"
    log editor-package pnpm -C editor run package
    log editor-package-smoke pnpm -C editor run package:smoke
}
performance() {
    require_stage fixtures
    # This is the matched-host comparison, not a portable GPU benchmark.
    # Run it alone after all builds/tests have stopped.
    log quad-batching xvfb-run -a ctest --test-dir "$debug" --output-on-failure \
        --no-tests=error -R noveltea_benchmark_native_quad_batching
    {
        uname -a
        lscpu
        dpkg-query -W libgl1-mesa-dri libglx-mesa0 xvfb || true
        xvfb-run -a glxinfo -B || true
    } > "$report/performance-host.txt" 2>&1
    log performance xvfb-run -a python3 scripts/spatial-2d-baseline.py \
        --output "$report/performance" --cli "$cli" \
        --benchmark "$debug/apps/benchmark/noveltea-benchmark-app" \
        --revision "$native_revision" --workload all --frames 300 --repeats 3 \
        --require-clean --check-phase2-gates
}
run_stage native
run_stage fixtures
run_stage web
run_stage editor
run_stage performance
printf '\nReports: %s\n' "$report"
if [[ "$stage" == all ]]; then
    printf 'All scripted gates completed. Review logs, host equivalence and named witnesses before accepting ADR 0005 or closing #687.\n'
fi
