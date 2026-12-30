import assert from 'node:assert/strict';
import { execFileSync, spawnSync } from 'node:child_process';
import { chmodSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { test } from 'node:test';
import { fileURLToPath } from 'node:url';

const extendedWorkflow = readFileSync(
  new URL('../../.github/workflows/extended-qualification.yml', import.meta.url),
  'utf8',
);

function extendedSourceJob() {
  const match = extendedWorkflow.match(/^  source:\n[\s\S]*?(?=^  [\w-]+:|$(?![\s\S]))/m);
  assert.ok(match, 'Missing extended source job');
  return match[0];
}

test('viewport-enabled native CI builds receive the separate editor shader tree', () => {
  const readWorkflow = (name) => readFileSync(
    new URL(`../../.github/workflows/${name}.yml`, import.meta.url), 'utf8');
  const job = (workflow, name) => {
    const match = workflow.match(new RegExp(`^  ${name}:\\n[\\s\\S]*?(?=^  [\\w-]+:|$(?![\\s\\S]))`, 'm'));
    assert.ok(match, `Missing job ${name}`);
    return match[0];
  };
  const consumers = {
    build: ['linux-native-build', 'web-preview'],
    coverage: ['native'],
    'extended-qualification': ['linux-cooperative', 'linux-sanitize'],
  };
  for (const [workflow, names] of Object.entries(consumers)) {
    const source = readWorkflow(workflow);
    const producer = job(source, 'shader-assets');
    assert.match(producer, /-DNOVELTEA_ENABLE_EDITOR_VIEWPORT=ON/);
    assert.match(producer, /-DNOVELTEA_SHADER_SET=editor/);
    assert.match(producer, /name: noveltea-editor-shader-assets\s+path: build\/generated-assets\/editor-viewport/);
    for (const name of names) {
      const consumer = job(source, name);
      assert.match(consumer, /name: noveltea-editor-shader-assets\s+path: build\/prebuilt-shader-assets\/editor-viewport/,
        `${workflow}/${name} must restore editor shaders before configure`);
    }
  }
});

test('both downloaded Linux CLI candidates require focused rendering qualification', () => {
  const workflow = readFileSync(new URL('../../.github/workflows/build.yml', import.meta.url), 'utf8');
  for (const name of ['linux-cli-certify', 'production-desktop-launch-linux']) {
    const source = workflow.match(new RegExp(`^  ${name}:\\n[\\s\\S]*?(?=^  [\\w-]+:|$(?![\\s\\S]))`, 'm'))?.[0];
    assert.ok(source, `Missing ${name}`);
    const verified = source.indexOf('release-candidate.mjs verify');
    const cpu = source.indexOf('focused_render_isolation.py --sudo --cpu-only');
    const isolated = source.indexOf('focused_render_isolation.py --sudo \\');
    assert.ok(verified >= 0 && verified < cpu && cpu < isolated, `${name} must qualify verified downloaded bytes`);
    assert.match(source, /path: build\/reports\/cli-focused-rendering/);
    assert.match(source, /if-no-files-found: error/);
    assert.doesNotMatch(source.slice(cpu, isolated), /continue-on-error/);
  }
});

test('Extended Build authorization requires a trusted master Build run', () => {
  const source = extendedSourceJob();
  assert.match(source, /github\.repository == 'Cruel\/nt' && github\.ref == 'refs\/heads\/master'/);
  assert.doesNotMatch(source, /build-release-refactor-641/);
  assert.doesNotMatch(source, /PREVIEW_BUILD_RUN_ID/);
});

test('read-only Extended Linux vcpkg jobs reuse the linux-debug binary cache fallback', () => {
  for (const name of ['linux-cooperative', 'linux-sanitize']) {
    const job = extendedWorkflow.match(
      new RegExp(`^  ${name}:\\n[\\s\\S]*?(?=^  [\\w-]+:|$(?![\\s\\S]))`, 'm'),
    )?.[0];
    assert.ok(job, `Missing ${name}`);
    assert.match(
      job,
      /uses:\s*\.\/\.github\/actions\/setup-linux-vcpkg[\s\S]*?read-only:\s*"true"[\s\S]*?binary-fallback-scope:\s*linux-debug/,
      `${name} must fall back to the warm linux-debug vcpkg binary cache`,
    );
  }
});

test('Android metadata-only update fixtures preserve gameplay while changing the app version', () => {
  const root = mkdtempSync(path.join(tmpdir(), 'noveltea-android-revisions-'));
  const generator = fileURLToPath(
    new URL('../../editor/scripts/materialize-native-platform-export-fixture.mjs', import.meta.url),
  );
  const sourceGallery = readFileSync(
    new URL('../../tests/fixtures/native-platform-export-web/records/rooms/gallery.yaml', import.meta.url),
    'utf8',
  );
  try {
    for (const revision of [1, 2]) {
      const destination = path.join(root, `revision-${revision}`);
      execFileSync(process.execPath, [
        generator,
        '--root',
        destination,
        '--target',
        'android',
        '--revision',
        String(revision),
      ]);
      const gallery = readFileSync(path.join(destination, 'records/rooms/gallery.yaml'), 'utf8');
      assert.equal(gallery, sourceGallery, 'App version update must not silently alter gameplay');
      const manifest = readFileSync(path.join(destination, 'project.yaml'), 'utf8');
      assert.match(manifest, new RegExp(`versionName: 2026-10-09\\.${revision}`));
    }
  } finally {
    rmSync(root, { recursive: true, force: true });
  }
});

test('Android SDK installation retries a broken NDK archive without preserving incomplete packages', () => {
  const script = fileURLToPath(
    new URL('../../scripts/ci/install-android-sdk-packages.sh', import.meta.url),
  );
  const root = mkdtempSync(path.join(tmpdir(), 'noveltea-android-sdk-retry-'));
  try {
    const cmdline = path.join(root, 'cmdline-tools/latest/bin');
    const mockBin = path.join(root, 'bin');
    mkdirSync(cmdline, { recursive: true });
    mkdirSync(mockBin);
    const manager = path.join(cmdline, 'sdkmanager');
    writeFileSync(
      manager,
      `#!/usr/bin/env bash
set -euo pipefail
count_file="$ANDROID_HOME/attempts"
count=0
if [[ -f "$count_file" ]]; then count=$(cat "$count_file"); fi
count=$((count + 1))
printf '%s' "$count" > "$count_file"
if (( count == 1 )); then
  mkdir -p "$ANDROID_HOME/.temp" "$ANDROID_HOME/ndk/$ANDROID_NDK_VERSION"
  printf 'corrupt' > "$ANDROID_HOME/.temp/download.zip"
  exit 7
fi
[[ ! -e "$ANDROID_HOME/.temp/download.zip" ]] || exit 8
mkdir -p "$ANDROID_HOME/ndk/$ANDROID_NDK_VERSION" "$ANDROID_HOME/cmake/$ANDROID_CMAKE_VERSION"
touch "$ANDROID_HOME/ndk/$ANDROID_NDK_VERSION/source.properties"
touch "$ANDROID_HOME/cmake/$ANDROID_CMAKE_VERSION/source.properties"
`,
    );
    chmodSync(manager, 0o755);
    writeFileSync(path.join(mockBin, 'sleep'), '#!/usr/bin/env sh\nexit 0\n');
    chmodSync(path.join(mockBin, 'sleep'), 0o755);
    execFileSync('bash', [script], {
      env: {
        ...process.env,
        PATH: `${mockBin}:${process.env.PATH}`,
        ANDROID_HOME: root,
        ANDROID_API_LEVEL: '35',
        ANDROID_BUILD_TOOLS_VERSION: '35.0.0',
        ANDROID_NDK_VERSION: '28.2.13676358',
        ANDROID_CMAKE_VERSION: '3.31.6',
      },
    });
    assert.equal(readFileSync(path.join(root, 'attempts'), 'utf8'), '2');
  } finally {
    rmSync(root, { recursive: true, force: true });
  }
});
