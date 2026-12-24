#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
cd "$PROJECT_ROOT"

# CMake configure runs schema generators that import workspace packages.
if command -v pnpm >/dev/null 2>&1; then
    echo "[bootstrap] Installing workspace JS dependencies..."
    pnpm install --frozen-lockfile --prefer-offline
else
    echo "[bootstrap] pnpm not found; skipping JS dependency install" >&2
fi

if [[ "$(uname -s)" == "Linux" ]]; then
    if [[ -z "${VCPKG_ROOT:-}" && -d "$HOME/dev/vcpkg" ]]; then
        export VCPKG_ROOT="$HOME/dev/vcpkg"
    fi

    if [[ ! -f "build/linux-debug/compile_commands.json" ]]; then
        if ! command -v cmake >/dev/null 2>&1; then
            echo "[bootstrap] cmake not found; skipping CMake configure" >&2
        elif [[ -z "${VCPKG_ROOT:-}" || ! -d "$VCPKG_ROOT" ]]; then
            echo "[bootstrap] VCPKG_ROOT is not set to a valid directory; skipping CMake configure" >&2
        else
            CMAKE_PATH="$PATH"
            HAVE_CLI=0
            if [[ -n "${NOVELTEA_CLI:-}" && -x "$NOVELTEA_CLI" ]] || [[ -x "build/cli/linux/noveltea" ]] || command -v noveltea >/dev/null 2>&1; then
                HAVE_CLI=1
            else
                COMMON_GIT_DIR="$(git rev-parse --path-format=absolute --git-common-dir 2>/dev/null || true)"
                MAIN_REPO_ROOT="${T3CODE_PROJECT_ROOT:-${COMMON_GIT_DIR%/.git}}"
                if [[ -n "$MAIN_REPO_ROOT" && -x "$MAIN_REPO_ROOT/build/cli/linux/noveltea" ]]; then
                    CMAKE_PATH="$MAIN_REPO_ROOT/build/cli/linux:$CMAKE_PATH"
                    HAVE_CLI=1
                fi
            fi

            if [[ "$HAVE_CLI" -eq 0 ]]; then
                echo "[bootstrap] NovelTea host CLI not found; run 'pnpm -C editor run noveltea:build' in the primary checkout, then re-run" >&2
            else
                echo "[bootstrap] Configuring linux-debug preset (compile_commands.json)..."
                mkdir -p build
                if command -v flock >/dev/null 2>&1; then
                    PATH="$CMAKE_PATH" flock build/.bootstrap.lock cmake --preset linux-debug
                else
                    PATH="$CMAKE_PATH" cmake --preset linux-debug
                fi
            fi
        fi
    else
        echo "[bootstrap] build/linux-debug/compile_commands.json already present; skipping CMake configure"
    fi
fi
