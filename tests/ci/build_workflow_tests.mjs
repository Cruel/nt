import assert from 'node:assert/strict';
import { execFileSync, spawnSync } from 'node:child_process';
import { chmodSync, mkdirSync, mkdtempSync, readFileSync, readdirSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { test } from 'node:test';
import { fileURLToPath } from 'node:url';

const workflow = readFileSync(new URL('../../.github/workflows/build.yml', import.meta.url), 'utf8');
const coverageWorkflow = readFileSync(new URL('../../.github/workflows/coverage.yml', import.meta.url), 'utf8');
const extendedWorkflow = readFileSync(new URL('../../.github/workflows/extended-qualification.yml', import.meta.url), 'utf8');
const releaseWorkflow = readFileSync(
  new URL('../../.github/workflows/release.yml', import.meta.url),
  'utf8',
);
const cmakePresets = JSON.parse(
  readFileSync(new URL('../../CMakePresets.json', import.meta.url), 'utf8'),
);
const rootCmake = readFileSync(new URL('../../CMakeLists.txt', import.meta.url), 'utf8');
const nativeCoverageCmake = readFileSync(
  new URL('../../cmake/NovelTeaCoverage.cmake', import.meta.url),
  'utf8',
);
const compilerPolicyCmake = readFileSync(
  new URL('../../cmake/NovelTeaCompilerPolicy.cmake', import.meta.url),
  'utf8',
);
const windowsSoftwareGlSetup = readFileSync(
  new URL('../../scripts/setup-windows-software-opengl.ps1', import.meta.url),
  'utf8',
);
const windowsReleaseSmoke = readFileSync(
  new URL('../../tests/native_cli/windows_release_smoke.py', import.meta.url),
  'utf8',
);
const editorPackageSmoke = readFileSync(
  new URL('../../editor/scripts/run-package-smoke.mjs', import.meta.url),
  'utf8',
);
const editorToolCmake = readFileSync(
  new URL('../../tools/editor_tool/CMakeLists.txt', import.meta.url),
  'utf8',
);
const nativeAuthoringCmake = readFileSync(
  new URL('../../tools/project_authoring/CMakeLists.txt', import.meta.url),
  'utf8',
);
const reconciliationTests = readFileSync(
  new URL('../../editor/src/renderer/test/native-authoring-reconciliation.test.ts', import.meta.url),
  'utf8',
);
const playerCmake = readFileSync(new URL('../../apps/player/CMakeLists.txt', import.meta.url), 'utf8');
const vcpkg = readFileSync(
  new URL('../../.github/actions/setup-linux-vcpkg/action.yml', import.meta.url),
  'utf8',
);
const cliBuildScript = readFileSync(
  new URL('../../editor/scripts/build-noveltea-cli.mjs', import.meta.url),
  'utf8',
);
const publicCliContracts = readFileSync(
  new URL('../../editor/scripts/certify-native-cli-public-contracts.mjs', import.meta.url),
  'utf8',
);
const candidateContracts = readFileSync(
  new URL('../../editor/scripts/certify-native-candidate-contracts.mjs', import.meta.url),
  'utf8',
);

const productionCandidateCatalog = JSON.parse(
  readFileSync(new URL('../../scripts/ci/release-candidates.json', import.meta.url), 'utf8'),
);
const candidateProducerAction = readFileSync(
  new URL('../../.github/actions/produce-candidate/action.yml', import.meta.url), 'utf8',
);

function releaseJob(name) {
  const match = releaseWorkflow.match(
    new RegExp(`^  ${name}:\\n[\\s\\S]*?(?=^  [\\w-]+:|$(?![\\s\\S]))`, 'm'),
  );
  assert.ok(match, `Missing release job ${name}`);
  return match[0];
}

function jobIn(source, name) {
  const match = source.match(new RegExp(`^  ${name}:\\n[\\s\\S]*?(?=^  [\\w-]+:|$(?![\\s\\S]))`, 'm'));
  assert.ok(match, `Missing job ${name}`);
  return match[0];
}
function job(name) { return jobIn(workflow, name); }
function coverageJob(name) { return jobIn(coverageWorkflow, name); }
function extendedJob(name) { return jobIn(extendedWorkflow, name); }

function step(source, name) {
  const start = source.indexOf(`- name: ${name}\n`);
  assert.notEqual(start, -1, `Missing step ${name}`);
  const end = source.indexOf('- name: ', start + 1);
  return source.slice(start, end === -1 ? undefined : end);
}

function field(source, name) {
  const match = source.match(new RegExp(`^\\s+${name}: (.+)$`, 'm'));
  assert.ok(match, `Missing field ${name}`);
  return match[1];
}

test('Build produces one explicitly qualified candidate for every source-owned shipping row', () => {
  const ids = Object.keys(productionCandidateCatalog.candidates);
  assert.equal(ids.length, 20);
  for (const id of ids) {
    assert.ok(workflow.includes(`candidate: ${id}`) ||
      workflow.includes(`- ${id}\n`) || workflow.includes(`--candidate ${id}`),
    `Missing Build candidate producer row ${id}`);
  }
  const required = [
    'production-web-variants', 'production-linux-release-cli',
    'production-host-cli-windows', 'production-android-arm64',
    'production-desktop-player-linux', 'production-editor-host-linux',
  ];
  for (const name of required) {
    assert.match(job(name), /actions\/produce-candidate/);
    assert.match(job(name), /matrix:|candidate:/);
    assert.doesNotMatch(job(name), /needs: release-inventory|needs: publish/);
  }
  assert.match(candidateProducerAction, /release-candidate\.mjs produce/);
  assert.match(candidateProducerAction, /release-candidate\.mjs verify/);
  assert.match(candidateProducerAction, /actions\/upload-artifact@v7/);
  assert.match(candidateProducerAction, /if-no-files-found: error/);
  assert.match(job('production-desktop-player-linux'), /glibc 2\.28/);
  assert.match(job('production-linux-release-cli'), /glibc 2\.36/);
  assert.match(job('production-host-cli-windows'), /MinGW GNU/);
  assert.match(job('production-editor-host-linux'), /stage-editor-candidate\.mjs/);
  const launch = job('production-desktop-launch-linux');
  assert.match(launch, /needs: \[production-desktop-player-linux, production-linux-release-cli\]/);
  assert.match(launch, /materialize-candidate-template\.mjs/);
  for (const platform of ['linux', 'windows', 'macos'])
    assert.match(launch, new RegExp(`${platform}_release_smoke\\.py`));
  assert.match(launch, /release-candidate\.mjs verify/);
});

test('Linux native correctness gates the exact Debug producer and every independent consumer', () => {
  const producer = job('linux-native-build');
  const ctest = job('linux-native-ctest');
  const lab = job('linux-native-feature-lab');
  const gate = job('linux');
  assert.equal(field(gate, 'name'), 'Linux desktop native correctness');
  assert.equal(field(gate, 'needs'), '[linux-native-build, linux-native-ctest, linux-native-feature-lab]');
  assert.equal(field(gate, 'if'), '${{ always() }}');
  assert.equal(field(gate, 'BUILD_RESULT'), '${{ needs.linux-native-build.result }}');
  assert.equal(field(gate, 'CTEST_RESULT'), '${{ needs.linux-native-ctest.result }}');
  assert.equal(field(gate, 'FEATURE_LAB_RESULT'), '${{ needs.linux-native-feature-lab.result }}');
  assert.match(gate, /test "\$BUILD_RESULT" = success/);
  assert.match(gate, /test "\$CTEST_RESULT" = success/);
  assert.match(gate, /test "\$FEATURE_LAB_RESULT" = success/);
  assert.match(producer, /timeout-minutes: 150/);
  assert.match(producer, /name: Build excluded native CLI certification target/);
  assert.match(producer, /name: Clang-certify standalone host Narrative sources/);
  assert.match(producer, /name: Enforce C\+\+ runtime and dependency policy/);
  assert.match(producer, /linux-native-shards\.py plan/);
  assert.match(producer, /linux-native-build-artifact\.sh pack/);
  assert.match(producer, /test-build-id: .*steps\.test-build\.outputs\.artifact-id/);
  assert.match(ctest, /fail-fast: false/);
  assert.match(ctest, /shard: \[native-1, native-2, native-3, native-4, cli-1, cli-2\]/);
  assert.match(ctest, /linux-native-shards\.py run "\$SHARD"/);
  for (const suite of [ctest, lab]) {
    assert.equal(field(suite, 'needs'), 'linux-native-build');
    assert.equal(field(suite, 'runs-on'), field(producer, 'runs-on'));
    assert.match(suite, /timeout-minutes: 150/);
    assert.match(step(suite, 'Restore native test build'), /artifact-id: .*needs\.linux-native-build\.outputs\.(test-build-id|feature-lab-id)/);
    assert.doesNotMatch(suite, /cmake --build|setup-ccache|save-ccache|setup-linux-vcpkg/);
  }
  assert.match(step(lab, 'Restore native test build'), /artifact-id: .*needs\.linux-native-build\.outputs\.feature-lab-id/);
  assert.match(step(lab, 'Restore native test build'), /profile: feature-lab/);
  assert.match(producer, /feature-lab-id: .*steps\.feature-lab-build\.outputs\.artifact-id/);
  assert.match(step(lab, 'Stage pinned FFmpeg for Feature Lab'), /private-media-tools\.mjs/);
  assert.match(step(lab, 'Feature Lab authored Tests'), /--no-daemon --project tests\/projects\/feature-lab --json test run/);
  const restore = readFileSync(new URL('../../.github/actions/restore-linux-native-build/action.yml', import.meta.url), 'utf8');
  assert.match(restore, /artifact-ids: .*inputs\.artifact-id/);
  assert.match(restore, /linux-native-build-artifact\.sh restore/);
  assert.doesNotMatch(restore, /setup-ccache|save-ccache|setup-linux-vcpkg|cmake --build/);
});

test('Extended Build authorization polls only pending states and rejects all terminal failures', () => {
  const source = extendedJob('source');
  const first = source.indexOf('for poll in $(seq 1 190); do');
  assert.notEqual(first, -1);
  const ending = '\n              done';
  const last = source.indexOf(ending, first);
  assert.notEqual(last, -1);
  const poll = source.slice(first, last + ending.length);
  const root = mkdtempSync(path.join(tmpdir(), 'noveltea-extended-build-gate-'));
  try {
    const gh = path.join(root, 'gh');
    const sleep = path.join(root, 'sleep');
    writeFileSync(gh, '#!/bin/sh\nprintf "%s\\n" "$MOCK_BUILD_STATE"\n');
    writeFileSync(sleep, '#!/bin/sh\nprintf "STILL_PENDING\\n"\nexit 77\n');
    chmodSync(gh, 0o755);
    chmodSync(sleep, 0o755);
    const run = (status, conclusion) => spawnSync('bash', ['-c', [
      'set -euo pipefail',
      "GITHUB_REPOSITORY='Cruel/nt'",
      `REQUESTED_SHA='${'a'.repeat(40)}'`,
      "source_branch='ci/build-release-refactor-641'",
      "run_id=''",
      poll,
      'echo "SELECTED:${run_id}"',
    ].join('\n')], {
      env: {
        ...process.env,
        PATH: `${root}${path.delimiter}${process.env.PATH}`,
        MOCK_BUILD_STATE: `12345\t${status}\t${conclusion}`,
      },
      encoding: 'utf8',
      timeout: 4000,
    });
    const successful = run('completed', 'success');
    assert.equal(successful.status, 0, successful.stderr);
    assert.match(successful.stdout, /SELECTED:12345/);
    for (const conclusion of ['failure', 'cancelled', 'timed_out', 'action_required', 'skipped']) {
      const rejected = run('completed', conclusion);
      assert.equal(rejected.status, 1, conclusion);
      assert.match(rejected.stderr, new RegExp(`completed with ${conclusion}`));
      assert.doesNotMatch(rejected.stdout, /STILL_PENDING/);
    }
    const pending = run('in_progress', '');
    assert.equal(pending.status, 77, pending.stderr);
    assert.match(pending.stdout, /STILL_PENDING/);
  } finally {
    rmSync(root, { recursive: true, force: true });
  }
});

test('Extended stops on cancelled/timed-out exact-SHA Builds and waits for cold Build completion', () => {
  const source = extendedJob('source');
  assert.match(source, /timeout-minutes: 210/);
  assert.match(source, /seq 1 190/);
  assert.match(source, /--json databaseId,status,conclusion/);
  assert.match(source, /latest_status.*== completed/);
  assert.match(source, /latest_conclusion.*== success/);
  assert.match(source, /completed with.*latest_conclusion.*no Extended authorization/);
  assert.doesNotMatch(source, /--status failure/);
});

test('independent Editor checks run before artifact producers without weakening complete Editor certification', () => {
  const preflight = job('editor-preflight');
  assert.doesNotMatch(preflight, /^    needs:/m);
  assert.match(preflight, /pnpm -C editor run check/);
  assert.match(preflight, /vp test run/);
  assert.match(job('editor'), /needs: \[linux-cli, web-preview\]/);
  assert.match(job('editor'), /pnpm -C editor run test/);
  assert.match(coverageJob('editor'), /pnpm -C editor run test:coverage/);
  assert.match(job('editor'), /pnpm -C editor run package:smoke/);
  assert.match(job('examples'), /needs: \[linux-cli, web\]/);
  assert.match(job('examples'), /noveltea-host-cli-linux-x64/);
  assert.match(job('examples'), /noveltea-web-player-threads-release/);
});

test('source-owned production producers require the same pinned ABI floors as Release', () => {
  const desktop = job('production-desktop-player-linux');
  const web = job('production-web-variants');
  const android = job('production-android-arm64');
  assert.match(desktop, /linux-player-glibc228\.Dockerfile/);
  assert.match(desktop, /NOVELTEA_MAX_GLIBC_VERSION=2\.28/);
  assert.match(job('production-desktop-player-macos'), /macos-26/);
  assert.match(web, /EMSDK_VERSION/);
  assert.match(web, /-DBUILD_TESTING=OFF/);
  assert.match(android, /ANDROID_NDK_VERSION/);
  assert.match(android, /verify-android-load-alignment/);
  assert.match(android, /assembleRelease/);
  assert.match(android, /gradle\/actions\/setup-gradle@v5/);
  assert.match(android, /cache-read-only: \$\{\{ github\.ref != 'refs\/heads\/master'/);
  assert.match(android, /caches\/build-cache-1/);
  const androidSettings = readFileSync(new URL('../../android/settings.gradle', import.meta.url), 'utf8');
  assert.equal((androidSettings.match(/maven-central\.storage-download\.googleapis\.com\/maven2/g) || []).length, 2);
  assert.equal((androidSettings.match(/System\.getenv\("GITHUB_ACTIONS"\) == "true"/g) || []).length, 2);
  assert.match(androidSettings, /mavenCentral\(\)/);
  assert.match(job('android-debug-build'), /android-player-x64-debug/);
  assert.match(job('production-editor-host-linux'), /NOVELTEA_MAX_GLIBC_VERSION=2\.36/);
});

test('native-only pinned cancellation warms its own broker before measuring the worker', () => {
  const lifecycle = readFileSync(
    new URL('../../editor/scripts/certify-native-cli-owner-lifecycle.mjs', import.meta.url),
    'utf8',
  );
  const warm = lifecycle.indexOf("execute(['validate'], pinnedEnvironment)");
  const launch = lifecycle.indexOf("const command = spawn(");
  assert.ok(warm > 0 && launch > warm);
  assert.match(lifecycle, /residentStatus\(pinnedEnvironment\)/);
  assert.match(lifecycle, /Certification runtime root is not isolated/);
  assert.match(lifecycle, /snapshotHandoffs/);
  assert.match(lifecycle, /NOVELTEA_CLI_CERTIFICATION_PINNED_BARRIER: marker/);
  assert.match(lifecycle, /Daemon status:/);
});

test('sanitizer CI keeps optimized instrumentation and a bounded first-party test selection', () => {
  const sanitizerPreset = cmakePresets.configurePresets.find(
    (preset) => preset.name === 'linux-sanitize',
  );
  assert.ok(sanitizerPreset);
  assert.equal(sanitizerPreset.cacheVariables.NOVELTEA_ENABLE_SANITIZERS, 'ON');
  assert.equal(sanitizerPreset.cacheVariables.NOVELTEA_BUILD_FUZZERS, 'ON');
  for (const flags of ['CMAKE_C_FLAGS_DEBUG', 'CMAKE_CXX_FLAGS_DEBUG']) {
    assert.match(sanitizerPreset.cacheVariables[flags], /-O1\b/);
    assert.doesNotMatch(sanitizerPreset.cacheVariables[flags], /-DNDEBUG\b/);
  }
  const lane = step(
    extendedJob('linux-sanitize'),
    'Run strict ASan, LeakSanitizer, UBSan, and parser fuzz smoke tests',
  );
  assert.match(lane, /ASAN_OPTIONS: detect_leaks=1:halt_on_error=1/);
  assert.match(lane, /-L '\^\(asan-smoke\|fuzz-smoke\)\$'/);
  assert.match(lane, /--timeout 300/);
  assert.doesNotMatch(lane, /\s-E\s/);
  assert.match(
    nativeAuthoringCmake,
    /native_authoring_yaml[\s\S]*?PROPERTIES LABELS "asan-smoke"/,
  );
  assert.match(
    readFileSync(new URL('../../tests/CMakeLists.txt', import.meta.url), 'utf8'),
    /LABELS "robustness;fuzz-smoke"/,
  );
});

test('optimized GCC sanitizers preserve strict warnings except libstdc++ regex false positives', () => {
  assert.match(
    compilerPolicyCmake,
    /CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND NOVELTEA_ENABLE_SANITIZERS/,
  );
  assert.match(compilerPolicyCmake, /-Wno-error=maybe-uninitialized/);
  assert.match(compilerPolicyCmake, /target_compile_options\("\$\{target\}" PRIVATE -Werror\)/);
  assert.doesNotMatch(compilerPolicyCmake, /-Wno-error(?![=-])/);
});

test('Windows Build and Release provision pinned software GL only for an actual player launch', () => {
  const setupName = 'Install pinned software OpenGL for Windows player launch';
  const buildWindows = job('windows-native-tests');
  const releaseWindows = releaseJob('desktop-hosts');
  for (const lane of [buildWindows, releaseWindows]) {
    const installation = step(lane, setupName);
    const launch = step(
      lane,
      lane === buildWindows
        ? 'Launch exact current Windows player template through native C++ export'
        : 'Export and launch real Windows player through native C++ CLI',
    );
    assert.match(installation, /scripts\/setup-windows-software-opengl\.ps1/);
    assert.ok(lane.indexOf(installation) < lane.indexOf(launch));
    assert.match(launch, /tests\/native_cli\/windows_release_smoke\.py/);
  }
  assert.match(windowsSoftwareGlSetup, /\$version = '26\.2\.4'/);
  assert.match(windowsSoftwareGlSetup, /mesa3d-\$version-release-msvc\.7z/);
  assert.match(windowsSoftwareGlSetup, /351fc8c8b695878ffb3eaa044b3ead08672a48b1a045e3c3e3975811df0f6695/);
  assert.match(windowsSoftwareGlSetup, /Get-FileHash.*SHA256/);
  assert.match(windowsSoftwareGlSetup, /libgallium_wgl\.dll/);
  assert.match(windowsReleaseSmoke, /shutil\.copytree\(output, launch_root\)/);
  assert.match(windowsReleaseSmoke, /'GALLIUM_DRIVER': 'llvmpipe'/);
  assert.match(windowsReleaseSmoke, /\[renderer\] bgfx core initialized:/);
});

test('Linux production CLI enables its cross-host export certification targets explicitly', () => {
  const producer = job('linux-cli');
  const certification = step(
    producer,
    'Certify cross-host native macOS and Android export and publication recovery',
  );
  assert.match(rootCmake, /option\(NOVELTEA_CLI_CROSS_HOST_EXPORT_CERTIFY/);
  assert.match(
    rootCmake,
    /if\(NOVELTEA_CLI_CROSS_HOST_EXPORT_CERTIFY\)[\s\S]{0,260}enable_testing\(\)/,
  );
  assert.match(
    editorToolCmake,
    /if\(BUILD_TESTING OR NOVELTEA_CLI_CROSS_HOST_EXPORT_CERTIFY\)/,
  );
  assert.match(
    certification,
    /cmake --preset linux-authoring-release -DNOVELTEA_CLI_CROSS_HOST_EXPORT_CERTIFY=ON/,
  );
  assert.match(certification, /-DNOVELTEA_PREBUILT_SHADER_ASSET_ROOT=/);
  assert.match(certification, /-DNOVELTEA_COMPILE_SHADERS=OFF/);
  for (const target of [
    'noveltea-cli-macos-export-certify',
    'noveltea-cli-android-export-certify',
    'noveltea-cli-platform-publication-certify',
  ]) {
    assert.ok(editorToolCmake.includes(`add_executable(${target}`));
    assert.ok(certification.includes(target));
  }
  assert.ok(
    certification.indexOf('cmake --preset linux-authoring-release') <
      certification.indexOf('cmake --build --preset linux-authoring-release'),
  );
  assert.match(certification, /ctest --test-dir build\/linux-authoring-release/);
});

test('Linux host CLI builds the renderer before checking native production closure', () => {
  const linuxCli = job('linux-cli');
  const renderer = step(linuxCli, 'Build renderer required by native production closure');
  const closure = step(linuxCli, 'Certify native production closure');
  assert.match(renderer, /pnpm -C editor exec vp build/);
  assert.match(closure, /pnpm -C editor run check:native-production-closure/);
  assert.ok(linuxCli.indexOf(renderer) < linuxCli.indexOf(closure));
});

test('Linux installed CLI certification builds the renderer after packing native bundles', () => {
  const consumer = job('linux-cli-certify');
  const pack = step(consumer, 'Build native editor production bundles');
  const renderer = step(consumer, 'Build renderer required by installed CLI production certification');
  const certification = step(consumer, 'Certify installed native CLI production');
  assert.match(pack, /pnpm -C editor exec vp pack/);
  assert.match(renderer, /pnpm -C editor exec vp build/);
  assert.ok(consumer.indexOf(pack) < consumer.indexOf(renderer));
  assert.ok(consumer.indexOf(renderer) < consumer.indexOf(certification));
});

test('Windows native export certification installs pinned Node and Agent Kit dependencies', () => {
  const windows = job('windows-native-build');
  const installPnpm = step(windows, 'Install pnpm');
  const node = step(windows, 'Set up repository Node.js');
  const install = step(windows, 'Install dependencies for native Agent Kit generation');
  const nativeBuild = step(windows, 'Build native Windows platform exporter certification targets');
  assert.match(installPnpm, /pnpm\/action-setup@v6/);
  assert.match(node, /node-version-file: .node-version/);
  assert.match(install, /pnpm install --frozen-lockfile/);
  assert.ok(windows.indexOf(installPnpm) < windows.indexOf(install));
  assert.ok(windows.indexOf(node) < windows.indexOf(install));
  assert.ok(windows.indexOf(install) < windows.indexOf(nativeBuild));
});

test('production CLI public contracts certify the installed direct C++ executable', () => {
  assert.match(
    candidateContracts,
    /'certify-native-cli-public-contracts\.mjs',[\s\S]*?production \? \[cli, '--production'\] : \[cli\]/,
  );
  assert.match(
    publicCliContracts,
    /assertInstalledNativeCliBuild\(cli\)/,
  );
});

test('standalone CI contract tests install the editor YAML parser before execution', () => {
  const policy = job('cxx-runtime-policy');
  const installPnpm = step(policy, 'Install pnpm for CI contract fixtures');
  const install = step(policy, 'Install workspace dependencies for YAML contract tests');
  const testContracts = step(policy, 'Test CI contracts');
  assert.match(installPnpm, /pnpm\/action-setup@v6/);
  assert.match(install, /pnpm install --frozen-lockfile/);
  assert.ok(policy.indexOf(installPnpm) < policy.indexOf(install));
  assert.ok(policy.indexOf(install) < policy.indexOf(testContracts));
});

test('native Project worker crash diagnosis runs only on Windows', () => {
  const workerHosts = job('native-authoring-hosts');
  const diagnosis = step(workerHosts, 'Diagnose Windows native authoring worker failure');
  assert.equal(field(diagnosis, 'if'), "failure() && runner.os == 'Windows'");
});

test('native reconciliation fixture cleanup awaits native worker exit before deleting sources', () => {
  assert.doesNotMatch(reconciliationTests, /\bbridge\.close\(\)/);
  assert.match(
    reconciliationTests,
    /await bridge\.closeAndWait\(\);\s*await rm\(root, \{ recursive: true, force: true \}\)/,
  );
  assert.match(reconciliationTests, /const deterministicPollIntervalMs = 0;/);
  assert.doesNotMatch(reconciliationTests, /pollIntervalMs:\s*[1-9]/);
  assert.match(reconciliationTests, /pollIntervalMs: deterministicPollIntervalMs/g);
});

test('Release Linux and Windows standalone CLIs are never independently compiled', () => {
  const linux = releaseJob('shader-assets');
  const windows = releaseJob('windows-cli');
  assert.match(linux, /candidate: linux-release-cli-x64/);
  assert.match(windows, /candidate: windows-release-cli-x64/);
  for (const job of [linux, windows]) {
    assert.match(job, /uses: \.\/\.github\/actions\/restore-release-candidate/);
    assert.match(job, /build-run-id:/);
    assert.doesNotMatch(job, /cmake --build|noveltea:build|Build renderer required by native production certification/);
  }
  assert.match(windows, /objdump -p/);
  assert.match(windows, /libgcc_s_/);
  assert.match(windows, /libstdc/);
});

test('Windows CLI promotion requires one trusted cross-run producer, not a second compiler lane', () => {
  assert.doesNotMatch(releaseWorkflow, /^  windows-cli-build:\s*$/m);
  const windows = releaseJob('windows-cli');
  assert.match(windows, /needs: release-metadata/);
  assert.match(windows, /candidate: windows-release-cli-x64/);
  assert.match(windows, /noveltea-cli-windows-release-dist/);
  assert.match(windows, /attest-build-provenance/);
  assert.match(editorToolCmake, /target_link_options\(noveltea-native-cli PRIVATE -static -static-libgcc -static-libstdc\+\+\)/);
});

test('the shared candidate-restoration action restores executable modes and authenticates its Build run', () => {
  const restoration = readFileSync(
    new URL('../../.github/actions/restore-release-candidate/action.yml', import.meta.url), 'utf8');
  assert.match(restoration, /chmod \+x "\$CANDIDATE_ROOT\/\$CANDIDATE_EXECUTABLE"/);
  assert.match(restoration, /noveltea-ui-test-runner/);
  assert.match(restoration, /tools\/ffmpeg\/bin\/ffmpeg/);
  assert.match(restoration, /NOVELTEA_BUILD_RUN_ID:/);
  assert.match(restoration, /--stage "\$CANDIDATE_STAGE"/);
  for (const name of ['desktop-hosts', 'web', 'android']) {
    assert.match(releaseJob(name), /noveltea-release-native-cli-linux-x64|restore-release-candidate/);
  }
});

test('workflows do not spend Actions cache quota on package-manager or downloadable SDK caches', () => {
  const workflowRoot = new URL('../../.github/workflows/', import.meta.url);
  const sources = readdirSync(workflowRoot)
    .filter((name) => name.endsWith('.yml') || name.endsWith('.yaml'))
    .map((name) => readFileSync(new URL(name, workflowRoot), 'utf8'))
    .join('\n');
  assert.doesNotMatch(sources, /cache: pnpm/);
  assert.doesNotMatch(sources, /cache: gradle/);
  assert.doesNotMatch(sources, /name: Cache Emscripten SDK/);
  assert.doesNotMatch(sources, /name: Cache SDL3 Android AAR/);
});

test('CLI certification receives same-run shader headers without depending on caches', () => {
  const producer = job('linux-cli');
  const consumer = job('linux-cli-certify');
  const upload = step(producer, 'Upload CLI certification shader headers');
  const download = step(consumer, 'Download CLI certification shader headers');
  const cliUpload = step(producer, 'Upload NovelTea host CLI');
  const cliDownload = step(consumer, 'Download NovelTea host CLI');
  const artifact = 'noveltea-cli-certification-shader-headers';
  const includePath = 'build/linux-authoring-release/_deps/bgfx.cmake-src/bgfx/src';
  assert.match(upload, /uses: actions\/upload-artifact@/);
  assert.match(download, /uses: actions\/download-artifact@/);
  assert.ok(upload.includes(`name: ${artifact}`));
  assert.ok(download.includes(`name: ${artifact}`));
  assert.equal(field(upload, 'path'), includePath);
  assert.equal(field(download, 'path'), includePath);
  assert.equal(field(upload, 'if-no-files-found'), 'error');
  assert.equal(field(cliUpload, 'path'), 'build/cli/linux');
  assert.equal(field(cliDownload, 'path'), 'build/cli/linux');
  assert.equal(field(consumer, 'needs'), 'linux-cli');
  assert.doesNotMatch(consumer, /setup-linux-vcpkg|actions\/cache|run-id:/);
  const certification = step(consumer, 'Certify installed native CLI production');
  assert.match(certification, /pnpm -C editor run noveltea:certify/);
  assert.ok(consumer.indexOf(download) < consumer.indexOf(certification));
});

test('installed native CLI certification builds the required native production bundles in the clean job', () => {
  const consumer = job('linux-cli-certify');
  const bundleBuild = step(consumer, 'Build native editor production bundles');
  const certification = step(consumer, 'Certify installed native CLI production');
  assert.match(bundleBuild, /pnpm -C editor exec vp pack/);
  assert.ok(consumer.indexOf(bundleBuild) < consumer.indexOf(certification));
  assert.doesNotMatch(consumer, /matrix\.sections/);
});

test('vcpkg binary caches have independent bounded weekly configuration writers', () => {
  const binaries = step(vcpkg, 'Cache vcpkg binaries');
  const installed = step(vcpkg, 'Cache vcpkg installed tree');
  assert.doesNotMatch(vcpkg, /path: \.cache\/vcpkg\s*\n/);
  assert.equal(field(binaries, 'path'), '.cache/vcpkg-binary');
  assert.ok(field(binaries, 'key').includes("${{ inputs['binary-scope'] }}"));
  assert.ok(field(binaries, 'key').endsWith('${{ steps.window.outputs.week }}'));
  assert.doesNotMatch(binaries, /github\.sha/);
  assert.match(vcpkg, /node scripts\/ci\/pin-vcpkg\.mjs/);
  assert.match(vcpkg, /cache-budget\.mjs window/);
  assert.ok(field(binaries, 'key').includes("${{ inputs['cache-prefix'] }}"));
  assert.ok(
    binaries.includes(
      "restore-keys: |\n          ${{ inputs['cache-prefix'] }}-vcpkg-binary-${{ inputs['binary-scope'] }}-",
    ),
  );
  assert.match(binaries, /binary-fallback-scope/);
  assert.doesNotMatch(installed, /fallback|vcpkg-binary/);

  const expectedWriters = new Map([
    ['linux-native-build', 'linux-debug'],
    ['linux-cli', 'linux-authoring-release'],
    ['linux-cooperative', 'linux-no-threads'],
    ['linux-sanitize', 'linux-sanitize'],
  ]);
  const writers = new Set();
  for (const [jobName, scope] of expectedWriters) {
    const setup = step(['linux-cooperative', 'linux-sanitize'].includes(jobName) ? extendedJob(jobName) : job(jobName), 'Set up vcpkg');
    assert.equal(field(setup, 'binary-scope'), scope);
    assert.ok(!writers.has(scope), `vcpkg binary writer '${scope}' is shared by parallel jobs`);
    writers.add(scope);
  }
  assert.equal(field(step(extendedJob('linux-cooperative'), 'Set up vcpkg'), 'scope'), 'linux-debug');
  assert.equal(
    field(step(extendedJob('linux-cooperative'), 'Set up vcpkg'), 'binary-fallback-scope'),
    'linux-debug',
  );
});

test('expensive Windows production compilation restores strictly compatible object and dependency caches', () => {
  const host = job('production-host-cli-windows');
  const player = job('production-desktop-player-linux');
  const policy = job('windows-native-build');
  const debian = job('production-linux-release-cli');
  const compilerAction = readFileSync(
    new URL('../../.github/actions/setup-ccache/action.yml', import.meta.url), 'utf8',
  );

  const hostCache = step(host, 'Restore production CLI compiler objects');
  const hostBuild = step(host, 'Compile actual GNU/AppleClang production CLI');
  assert.match(host, /choco install ccache/);
  assert.match(debian, /ccache: "true"/);
  assert.match(step(debian, 'Restore Debian release CLI compiler objects'), /compiler: g\+\+/);
  assert.match(step(debian, 'Compile actual Debian glibc 2.36 release CLI'),
    /NOVELTEA_CLI_USE_CCACHE: "1"/);
  assert.match(debian, /Save Debian release CLI compiler objects/);
  assert.match(hostCache, /compiler: .*g\+\+/);
  assert.match(hostCache, /windows-gnu-cli-release/);
  assert.match(hostBuild, /NOVELTEA_CLI_USE_CCACHE: "1"/);
  assert.match(cliBuildScript, /CMAKE_C_COMPILER_LAUNCHER=ccache/);
  assert.match(cliBuildScript, /CMAKE_CXX_COMPILER_LAUNCHER=ccache/);
  assert.match(host, /Cache compiled Windows GNU CLI dependencies/);
  assert.equal(field(step(host, 'Cache compiled Windows GNU CLI dependencies'), 'path'), '.cache/vcpkg-binary');
  const gnuRestore = step(host, 'Cache compiled Windows GNU CLI dependencies');
  assert.match(gnuRestore, /uses: actions\/cache\/restore@v5/);
  assert.match(gnuRestore, /-r\$\{\{ github.run_id \}\}-a\$\{\{ github.run_attempt \}\}/);
  assert.match(gnuRestore, /restore-keys: \|\n\s+windows-2025-x64-gnu-vcpkg-compiled-v1-.*\}\}-\n/);
  assert.doesNotMatch(gnuRestore, /\n\s+windows-2025-x64-gnu-vcpkg-compiled-v1-.*\}\}\s*$/m);
  const gnuSave = step(host, 'Save refreshed Windows GNU CLI dependencies');
  assert.match(gnuSave, /uses: actions\/cache\/save@v5/);
  assert.match(gnuSave, /hashFiles\('\.cache\/vcpkg-binary\/\*\*\/\*\.zip'\) != steps\.windows-gnu-vcpkg-before\.outputs\.inventory/);
  assert.match(gnuSave, /github.ref == 'refs\/heads\/master'/);
  assert.match(compilerAction, /compiler="\$ANDROID_HOME\/ndk\/\$ANDROID_NDK_VERSION\/toolchains\/llvm\/prebuilt\/linux-x86_64\/bin\/clang\+\+"/);


  const playerCache = step(player, 'Restore compatible compiler objects');
  const playerBuild = step(player, 'Compile non-Linux release player with its production compiler');
  assert.match(player, /choco install ccache/);
  assert.match(playerCache, /compiler: .*cl\.exe/);
  assert.match(playerCache, /desktop-.*matrix\.preset/);
  assert.match(playerBuild, /CMAKE_CXX_COMPILER_LAUNCHER=ccache/);
  assert.match(player, /CCACHE_MAXSIZE: .*512M/);
  assert.match(host, /CCACHE_MAXSIZE: .*512M/);
  assert.match(compilerAction, /if \[\[ -n "\$\{\{ inputs\.compiler \}\}" \]\]/);

  const compiledPolicy = step(policy, 'Cache Windows compiled vcpkg dependencies');
  const compiledPlayer = step(player, 'Restore compiled non-Linux vcpkg packages');
  assert.match(compiledPolicy, /windows-2025-x64-vcpkg-compiled-v2/);
  assert.equal(field(compiledPolicy, 'path'), '.cache/vcpkg-binary');
  assert.match(compiledPlayer, /windows-2025-x64-vcpkg-compiled-v2/);
  assert.doesNotMatch(compiledPolicy, /\n\s*\.cache\/vcpkg\s*\n/);
  assert.doesNotMatch(compiledPlayer, /\n\s*\.cache\/vcpkg\s*\n/);
  assert.doesNotMatch(step(host, 'Cache compiled Windows GNU CLI dependencies'), /\n\s*\.cache\/vcpkg\s*\n/);
  // Build directories, including uncompressed static libs, are never shared as dependency caches.
  assert.doesNotMatch(compiledPolicy, /build\/windows-release/);
});

test('compiler cache refresh and maintenance are explicit, scoped, and observable', () => {
  const setup = readFileSync(
    new URL('../../.github/actions/setup-ccache/action.yml', import.meta.url), 'utf8',
  );
  const save = readFileSync(
    new URL('../../.github/actions/save-ccache/action.yml', import.meta.url), 'utf8',
  );
  const maintenance = readFileSync(
    new URL('../../.github/workflows/cache-maintenance.yml', import.meta.url), 'utf8',
  );
  assert.match(setup, /cache-budget\.mjs generation/);
  assert.match(setup, /restore-keys: \$\{\{ steps\.identity\.outputs\.prefix \}\}/);
  assert.match(setup, /ccache --zero-stats/);
  assert.doesNotMatch(setup, /uses: actions\/cache@/);
  assert.match(save, /ccache --print-stats/);
  assert.match(save, /cache-budget\.mjs refresh/);
  assert.match(save, /steps\.save-start\.outputs\.publisher == 'true'/);
  assert.match(save, /steps\.save-start\.outputs\.refresh == 'true'/);
  assert.match(job('linux-native-build'), /CCACHE_MAXSIZE: 1536M/);
  assert.match(job('windows-native-build'), /CCACHE_MAXSIZE: 1280M/);
  assert.match(job('android-debug-build'), /CCACHE_MAXSIZE: 896M/);
  assert.match(job('production-android-arm64'), /CCACHE_MAXSIZE: 896M/);
  assert.match(maintenance, /workflows: \[Build, Coverage, Extended Qualification\]/);
  assert.match(maintenance, /github\.event\.workflow_run\.event == 'push'/);
  assert.match(maintenance, /github\.event\.workflow_run\.head_branch == 'master'/);
  assert.match(maintenance, /github\.event\.workflow_run\.head_repository\.full_name == github\.repository/);
});

test('Linux ABI-floor and macOS compiled vcpkg archives have a single qualified master writer', () => {
  const cli = job('production-host-cli-windows');
  const player = job('production-desktop-player-linux');
  const linuxRestore = step(player, 'Restore exact Linux glibc 2.28 compiled vcpkg packages');
  const linuxSave = step(player, 'Save qualified Linux player compiled vcpkg packages');
  const macSave = step(player, 'Save qualified macOS player compiled vcpkg packages');
  const cliSave = step(cli, 'Save qualified macOS CLI compiled vcpkg packages');
  assert.equal(field(linuxRestore, 'path'), '.cache/vcpkg-binary-player-glibc228');
  assert.equal(field(linuxSave, 'path'), '.cache/vcpkg-binary-player-glibc228');
  assert.equal(field(macSave, 'path'), '.cache/vcpkg-binary');
  assert.equal(field(cliSave, 'path'), '.cache/vcpkg-binary');
  assert.match(linuxRestore, /manylinux-2.28-x64-player-compiled-v2-/);
  assert.match(linuxSave, /steps\.linux-player-vcpkg\.outputs\.cache-primary-key/);
  assert.match(macSave, /steps\.desktop-vcpkg\.outputs\.cache-primary-key/);
  assert.match(cliSave, /steps\.macos-vcpkg\.outputs\.cache-primary-key/);
  for (const stepText of [linuxSave, macSave, cliSave]) {
    assert.match(stepText, /github\.event_name == 'push'/);
    assert.match(stepText, /github\.ref == 'refs\/heads\/master'/);
    assert.match(stepText, /github\.repository == 'Cruel\/nt'/);
    assert.match(stepText, /outputs\.cache-hit != 'true'/);
    assert.match(stepText, /uses: actions\/cache\/save@v5/);
  }
  assert.match(linuxSave, /matrix\.variant == 'release'/);
  assert.match(macSave, /matrix\.variant == 'release'/);
  assert.ok(player.indexOf(linuxSave) > player.indexOf(step(player, 'Manifest and upload exact qualified desktop player')));
  assert.ok(cli.indexOf(cliSave) > cli.indexOf(step(cli, 'Manifest and upload actual native host CLI')));
});

test('CI publishes distinct informational coverage summaries and detailed artifacts', () => {
  const native = coverageJob('native');
  const editor = coverageJob('editor');
  const ctestJob = coverageJob('native-ctest');
  const cliJob = coverageJob('native-cli');
  const labJob = coverageJob('native-feature-lab');
  const mergeJob = coverageJob('native-combined');
  assert.match(step(native, 'Configure'), /NOVELTEA_ENABLE_COVERAGE=ON/);
  assert.match(step(job('linux-native-build'), 'Configure'), /NOVELTEA_ENABLE_COVERAGE=OFF/);
  assert.doesNotMatch(job('editor'), /test:coverage/);
  const ctest = step(ctestJob, 'CTest');
  const ctestReport = step(ctestJob, 'Report CTest coverage');
  const cliReset = step(cliJob, 'Reset native CLI CTest coverage counters');
  const cliCtest = step(cliJob, 'Native CLI CTest');
  const cliReport = step(cliJob, 'Report native CLI CTest coverage');
  const resetLab = step(labJob, 'Reset Feature Lab coverage counters');
  const lab = step(labJob, 'Feature Lab authored Tests');
  const labReport = step(labJob, 'Report Feature Lab coverage');
  const combined = step(mergeJob, 'Report combined native coverage');
  assert.match(step(native, 'Configure'), /NOVELTEA_BUILD_HOST_TOOLS=ON/);
  assert.match(step(native, 'Build Node coverage driver'), /vp pack/);
  assert.match(lab, /NOVELTEA_NATIVE_TOOL_BRIDGE: .*build\/linux-debug\/tools\/editor_tool\/noveltea-tooling-bridge/);
  assert.match(lab, /NOVELTEA_UI_TEST_RUNNER: .*build\/linux-debug\/tools\/editor_tool\/noveltea-ui-test-runner/);
  assert.match(lab, /--no-daemon --project tests\/projects\/feature-lab --json test run/);
  assert.match(lab, /export GCOV_PREFIX=/);
  assert.match(lab, /export GCOV_PREFIX_STRIP=0/);
  assert.match(lab, /cp -a .*gcov_build.*build\/linux-debug/);
  assert.ok(ctestJob.indexOf(step(ctestJob, 'Reset CTest coverage counters')) < ctestJob.indexOf(ctest));
  assert.ok(ctestJob.indexOf(ctest) < ctestJob.indexOf(ctestReport));
  assert.ok(cliJob.indexOf(cliReset) < cliJob.indexOf(cliCtest));
  assert.ok(cliJob.indexOf(cliCtest) < cliJob.indexOf(cliReport));
  assert.match(ctest, /linux-native-shards\.py --profile coverage run/);
  assert.match(cliCtest, /linux-native-shards\.py --profile coverage run/);
  // Detached daemon processes may outlive their CTest. CLI coverage is
  // isolated by CMake per test, then merged offline, not copied from a
  // suite-wide GCOV_PREFIX shared by processes with different lifetimes.
  assert.match(readFileSync('scripts/ci/linux-native-shards.py', 'utf8'), /COVERAGE_CLI, "-E", CLI_EXCLUDED\], 1/);
  assert.match(cliCtest, /native-coverage\.mjs restore-isolated build\/linux-debug/);
  assert.doesNotMatch(cliCtest, /export GCOV_PREFIX=/);
  assert.match(editorToolCmake, /RESOURCE_LOCK "noveltea_gcov_cli"/);
  assert.match(editorToolCmake, /ENVIRONMENT "NOVELTEA_TEST_COMPILER_IDENTITY=\$\{NOVELTEA_NATIVE_CLI_COMPILER_IDENTITY\}"/);
  assert.match(editorToolCmake, /set_property\(TEST "\$\{_native_cli_test\}" APPEND PROPERTY ENVIRONMENT\s+"GCOV_PREFIX=\$\{CMAKE_BINARY_DIR\}\.gcov-cli\/\$\{_native_cli_test\}"\s+"GCOV_PREFIX_STRIP=0"\s+"NOVELTEA_NATIVE_CLI_GCOV_ROOT=\$\{CMAKE_BINARY_DIR\}\.gcov-cli\/\$\{_native_cli_test\}"\)/);
  assert.match(editorToolCmake, /NOVELTEA_NATIVE_CLI_GCOV_PROCESS_ISOLATION=\$<BOOL:\$\{NOVELTEA_ENABLE_COVERAGE\}>/);
  const nativeCliSource = readFileSync('tools/editor_tool/native_cli.cpp', 'utf8');
  assert.match(nativeCliSource, /NOVELTEA_NATIVE_CLI_GCOV_PROCESS_ISOLATION/);
  assert.match(nativeCliSource, /isolate_native_cli_gcov_process\(\)/);
  const isolationHeader = readFileSync('tools/editor_tool/native_cli_gcov_isolation.hpp', 'utf8');
  assert.match(isolationHeader, /std::filesystem::create_directories\(isolated\)/);
  assert.match(isolationHeader, /setenv\("GCOV_PREFIX", isolated\.c_str\(\), 1\)/);
  // Both the CTest author and the native broker must report intentionally
  // terminated PID roots. The broker owns idle-worker retirement, which is
  // invisible to the Python test and can interrupt large gcda flushes.
  const broker = readFileSync('tools/editor_tool/tooling_daemon_broker.cpp', 'utf8');
  const terminate = broker.slice(broker.indexOf('void terminate_child_process(ChildProcess& process)\n{'));
  assert.match(terminate, /NOVELTEA_NATIVE_CLI_GCOV_ROOT/);
  assert.match(terminate, /terminated-process-pids\.txt/);
  assert.ok(terminate.indexOf('terminated-process-pids.txt') < terminate.indexOf('::kill(process.pid, SIGTERM)'));
  assert.match(step(native, 'Build excluded native CLI certification target'), /--target noveltea-cli-native-certify/);
  assert.ok(labJob.indexOf(resetLab) < labJob.indexOf(lab));
  assert.ok(labJob.indexOf(lab) < labJob.indexOf(labReport));
  assert.match(ctestReport, /native-coverage\.mjs report .*\/\$COVERAGE_REPORT/);
  assert.match(cliReport, /native-coverage\.mjs report .*\/\$COVERAGE_REPORT/);
  assert.match(labReport, /native-coverage\.mjs report .*\/feature-lab/);
  assert.match(combined, /native-coverage\.mjs merge/);
  for (const report of [ctestReport, cliReport, labReport, combined])
    assert.match(report, /coverage-summary\.mjs cpp .*GITHUB_STEP_SUMMARY/);
  assert.equal(field(step(native, 'Build'), 'id'), 'native_build');
  // Consumers use the exact output of one successful build. They can run
  // independently, but must not report or publish if restoration failed.
  for (const [suite, report] of [[ctestJob, ctestReport], [cliJob, cliReport], [labJob, labReport]]) {
    assert.equal(field(suite, 'needs'), 'native');
    assert.match(step(suite, 'Restore native test build'), /artifact-id: .*needs\.native\.outputs\.test-build-id/);
    assert.equal(field(report, 'if'), "${{ !cancelled() && steps.restore.outcome == 'success' }}");
    assert.equal(field(step(suite, 'Upload suite coverage'), 'if'), "${{ !cancelled() && steps.restore.outcome == 'success' }}");
    assert.doesNotMatch(suite, /cmake --build|setup-ccache/);
  }
  assert.equal(field(editor, 'needs'), 'native');
  assert.equal(field(mergeJob, 'needs'), '[native-ctest, native-ctest-2, native-cli, native-cli-2, native-cli-3, native-feature-lab]');
  for (const jobId of ['native-ctest', 'native-ctest-2', 'native-cli', 'native-cli-2', 'native-cli-3', 'native-feature-lab']) {
    assert.ok(step(mergeJob, 'Download exact suite reports').includes('needs.' + jobId + '.outputs.report-id'));
    assert.ok(field(step(mergeJob, 'Publish combined native coverage to Codecov'), 'if').includes("needs." + jobId + ".result == 'success'"));
  }
  assert.match(field(step(mergeJob, 'Publish combined native coverage to Codecov'), 'if'), /needs\.native-ctest\.result == 'success'.*needs\.native-cli\.result == 'success'.*needs\.native-feature-lab\.result == 'success'/);
  assert.match(step(native, 'Package exact instrumented test build'), /coverage-build-artifact\.sh pack/);
  assert.match(step(editor, 'Test and instrument editor'), /test:coverage/);
  assert.equal(field(step(editor, 'Test and instrument editor'), 'id'), 'editor-tests');
  for (const label of ['Summarize editor coverage', 'Publish editor coverage to Codecov'])
    assert.match(field(step(editor, label), 'if'), /steps\.editor-tests\.outcome == 'success'/);
  assert.equal(field(step(editor, 'Upload editor coverage'), 'if'), '${{ !cancelled() }}');
  assert.match(step(editor, 'Summarize editor coverage'), /coverage-summary\.mjs editor .*GITHUB_STEP_SUMMARY/);
  assert.match(step(mergeJob, 'Upload C++ coverage'), /name: noveltea-coverage-cpp/);
  assert.match(step(editor, 'Upload editor coverage'), /name: noveltea-coverage-editor/);
  assert.doesNotMatch(coverageWorkflow, /--fail-under/);
});

test('desktop player and authoring presets keep compatibility floors separate', () => {
  const presets = new Map(cmakePresets.configurePresets.map((preset) => [preset.name, preset]));
  const linuxPlayer = presets.get('linux-release');
  const linuxAuthoring = presets.get('linux-authoring-release');
  const windowsPlayer = presets.get('windows-release');
  const macPlayer = presets.get('macos-release');
  const macAuthoring = presets.get('macos-authoring-release');
  assert.ok(linuxPlayer && linuxAuthoring && windowsPlayer && macPlayer && macAuthoring);
  assert.equal(linuxPlayer.cacheVariables.VCPKG_TARGET_TRIPLET, 'x64-linux-noveltea');
  assert.match(linuxPlayer.cacheVariables.CMAKE_EXE_LINKER_FLAGS, /-static-libstdc\+\+ -static-libgcc/);
  assert.equal(linuxAuthoring.cacheVariables.VCPKG_TARGET_TRIPLET, 'x64-linux-authoring-noveltea');
  assert.equal(linuxAuthoring.cacheVariables.CMAKE_EXE_LINKER_FLAGS, '');
  assert.match(playerCmake, /CMAKE_SYSTEM_NAME STREQUAL "Linux"[\s\S]*LINKER:--as-needed/);
  assert.equal(windowsPlayer.cacheVariables.NOVELTEA_TARGET_WINDOWS_10_1809, 'ON');
  assert.equal(windowsPlayer.cacheVariables.CMAKE_C_FLAGS, undefined);
  assert.equal(windowsPlayer.cacheVariables.CMAKE_CXX_FLAGS, undefined);
  assert.match(rootCmake, /if\(NOVELTEA_TARGET_WINDOWS_10_1809\)/);
  assert.match(rootCmake, /NTDDI_VERSION=0x0A000006/);
  assert.equal(macPlayer.cacheVariables.CMAKE_OSX_DEPLOYMENT_TARGET, '11.0');
  assert.equal(macAuthoring.cacheVariables.CMAKE_OSX_DEPLOYMENT_TARGET, '14.0');
  assert.equal(macAuthoring.cacheVariables.VCPKG_TARGET_TRIPLET, 'arm64-osx-authoring-noveltea');
});

test('Windows MSVC producer builds lightweight and shipped targets once, and consumer runs the early suite', () => {
  const windowsPolicy = job('windows-native-build');
  const configure = step(windowsPolicy, 'Configure Windows release');
  const lightweightBuild = step(windowsPolicy, 'Build Windows lightweight native tests');
  const lightweightRun = step(job('windows-native-tests'), 'Test Windows lightweight native suites');
  const shippedBuild = step(windowsPolicy, 'Build shipped Windows targets');
  assert.match(configure, /-DVCPKG_MANIFEST_FEATURES=tests/);
  assert.match(configure, /-DBUILD_TESTING=ON/);
  assert.match(lightweightBuild, /--target noveltea_daemon_tests noveltea_runtime_cache_probe_tests noveltea_windows_project_watcher_tests/);
  assert.match(lightweightRun, /ctest --test-dir build\/windows-release --output-on-failure --no-tests=error -L early-windows/);
  assert.doesNotMatch(shippedBuild, /noveltea_daemon_tests|noveltea_runtime_cache_probe_tests|noveltea_windows_project_watcher_tests/);
  assert.ok(windowsPolicy.indexOf('Build Windows lightweight native tests') < windowsPolicy.indexOf('Build shipped Windows targets'));
});

test('Windows CLI builds directly against MinGW rather than a ScriptC host', () => {
  assert.match(cliBuildScript, /-dumpmachine/);
  assert.match(cliBuildScript, /noveltea-native-cli/);
  assert.doesNotMatch(cliBuildScript, /libwinpthread-scriptc\.a|SCRIPTC_CC|zigcc/);
  assert.match(cliBuildScript, /windows-cli-gnu/);
});

test('shader tool consumers use the pinned bgfx-matched nt-tools bundle', () => {
  assert.match(workflow, /^  NOVELTEA_SHADERC_TOOLCHAIN_TAG: r6$/m);

  const shaderAssets = job('shader-assets');
  const download = step(shaderAssets, 'Download standalone shaderc');
  assert.match(
    download,
    /Cruel\/nt-tools\/releases\/download\/\$NOVELTEA_SHADERC_TOOLCHAIN_TAG\/noveltea-bgfx-shaderc-linux-x64\.tar\.gz/,
  );
  assert.match(download, /test -x "\$shaderc_root\/bin\/shaderc"/);
  assert.match(download, /resources\/bgfx_shader\.sh/);
  assert.match(download, /BGFX_SHADER_INCLUDE=\$shaderc_root\/resources/);

  const hostCliDownload = step(job('linux-cli'), 'Download prebuilt embedded bgfx tool closure');
  assert.match(hostCliDownload, /gh release download "\$NOVELTEA_SHADERC_TOOLCHAIN_TAG"/);
});

test('C++ formatting remains a required independent pinned-tool check, not a shader dependency', () => {
  const format = job('cxx-format');
  assert.match(format, /name: C\+\+ formatting/);
  assert.match(
    format,
    /uses: astral-sh\/setup-uv@c18668ad3cf93ea998bef934396af7bb5c839dc7 # v10\.2\.0/,
  );
  assert.match(format, /enable-cache: false/);
  assert.match(step(format, 'Check C++ formatting'), /cmake\/RunClangFormat\.cmake/);
  assert.match(step(format, 'Check C++ formatting'), /-DMODE=check/);
  assert.doesNotMatch(job('shader-assets'), /^    needs:/m);
});

test('Web editor preview verifies the actual devtools-off and devtools-on Emscripten export surfaces', () => {
  const preview = job('web-preview');
  const build = step(preview, 'Verify devtools-off transport and build editor preview');
  assert.match(preview, /actions\/setup-node@v6/);
  assert.match(build, /-DNOVELTEA_ENABLE_DEVTOOLS=OFF/);
  assert.match(build, /check-web-editor-preview-exports\.mjs .*index\.js off/);
  assert.match(build, /-DNOVELTEA_ENABLE_DEVTOOLS=ON/);
  assert.match(build, /check-web-editor-preview-exports\.mjs .*index\.js on/);
  assert.ok(
    build.indexOf('-DNOVELTEA_ENABLE_DEVTOOLS=OFF') <
      build.indexOf('-DNOVELTEA_ENABLE_DEVTOOLS=ON'),
  );
});

test('editor-only shaders use a separate CI artifact consumed exclusively by the editor preview', () => {
  const producer = job('shader-assets');
  assert.match(producer, /-DNOVELTEA_ENABLE_EDITOR_VIEWPORT=ON/);
  assert.match(producer, /-DNOVELTEA_SHADER_SET=editor/);
  const upload = step(producer, 'Upload editor viewport shaders separately');
  assert.match(upload, /name: noveltea-editor-shader-assets/);
  assert.match(upload, /path: build\/generated-assets\/editor-viewport/);
  const download = step(job('web-preview'), 'Download editor viewport shader assets');
  assert.match(download, /name: noveltea-editor-shader-assets/);
  assert.match(download, /path: build\/prebuilt-shader-assets\/editor-viewport/);
  assert.equal(workflow.match(/name: noveltea-editor-shader-assets/g)?.length, 2);
});

test('Build qualifies native devtools and Release restores the exact two Linux production variants', () => {
  const linux = job('linux-native-build');
  assert.match(step(linux, 'Verify native devtools composition'),
    /check-native-devtools-symbols\.sh build\/linux-debug\/apps\/player\/noveltea-player on/);
  const producer = job('production-desktop-player-linux');
  assert.match(producer, /check-native-devtools-symbols\.sh build\/\$\{\{ matrix\.preset \}\}\/apps\/player\/noveltea-player/);
  const desktop = releaseJob('desktop-hosts');
  for (const [preset, id] of [
    ['linux-release', 'linux-player-x64-release'],
    ['linux-release-devtools', 'linux-player-x64-devtools'],
  ]) {
    assert.match(desktop, new RegExp('preset: '+preset+'\\s+variant: '+(id.endsWith('devtools')?'devtools':'release')+'\\s+candidate: '+id));
  }
  assert.match(desktop, /name: Restore and authenticate exact platform player candidate/);
  assert.doesNotMatch(desktop, /cmake --build/);
});

test('native coverage stages verified FFmpeg for Feature Lab video preparation', () => {
  const linux = coverageJob('native-feature-lab');
  const stage = step(linux, 'Stage pinned FFmpeg for Feature Lab');
  const tests = step(linux, 'Feature Lab authored Tests');
  // A failed policy or CTest still permits independent Feature Lab coverage,
  // but a failed native build cannot run any test using missing executables.
  assert.equal(field(linux, 'needs'), 'native');
  assert.match(stage, /node editor\/scripts\/private-media-tools\.mjs build\/coverage-media/);
  assert.match(tests, /NOVELTEA_FFMPEG: .*build\/coverage-media\/tools\/ffmpeg\/bin\/ffmpeg/);
  assert.ok(linux.indexOf(stage) < linux.indexOf(tests));
});

test('both native CLI consumers and Editor packaging inherit verified FFmpeg from qualified Build', () => {
  const restoration = readFileSync(new URL(
    '../../.github/actions/restore-release-candidate/action.yml', import.meta.url), 'utf8');
  assert.match(restoration, /tools\/ffmpeg\/bin\/ffmpeg/);
  const editor = releaseJob('desktop-editor');
  assert.match(editor, /restore-release-candidate/);
  assert.match(editor, /promote-editor-candidate\.mjs/);
  assert.doesNotMatch(editor, /noveltea:build|build-native-authoring-addon/);
});

test('artifact consumers do not wait for unrelated test and cooperative build jobs', () => {
  assert.equal(field(job('editor'), 'needs'), '[linux-cli, web-preview]');
  assert.equal(field(job('android-debug-build'), 'needs'), 'shader-assets');
  assert.equal(field(job('android'), 'needs'), '[android-debug-build, linux-cli]');
  assert.equal(field(extendedJob('linux-cooperative'), 'needs'), '[source, shader-assets]');
  assert.equal(field(extendedJob('android-cooperative'), 'needs'), '[source, shader-assets]');
});

test('Linux native shards keep the original per-suite parallelism on independent displays', () => {
  assert.doesNotMatch(workflow, /CTEST_PARALLEL_LEVEL:/);
  assert.match(step(job('linux-native-ctest'), 'Run exact native CTest shard'),
    /xvfb-run -a python3 scripts\/ci\/linux-native-shards\.py run/);
  const commands = extendedJob('linux-sanitize').split('\n').filter((line) => line.includes('ctest --test-dir'));
  assert.equal(commands.length, 2);
  for (const command of commands) assert.doesNotMatch(command, /--parallel|\s-j/);
});

test('sanitizer native Agent Kit generation has installed Node workspace dependencies', () => {
  const sanitizer = extendedJob('linux-sanitize');
  const node = step(sanitizer, 'Set up Node.js');
  const dependencies = step(sanitizer, 'Install workspace dependencies for native Agent Kit');
  const build = step(sanitizer, 'Build sanitizer targets');
  assert.match(node, /node-version-file: \.node-version/);
  assert.match(dependencies, /pnpm install --frozen-lockfile/);
  assert.ok(sanitizer.indexOf(step(sanitizer, 'Install pnpm')) < sanitizer.indexOf(node));
  assert.ok(sanitizer.indexOf(node) < sanitizer.indexOf(dependencies));
  assert.ok(sanitizer.indexOf(dependencies) < sanitizer.indexOf(build));
});

test('platform export fixtures use the maintained native materializer, not retired build tools', () => {
  const fixture = readFileSync(
    new URL('../../editor/scripts/run-platform-export-fixture.mjs', import.meta.url),
    'utf8',
  );
  assert.match(fixture, /materialize-native-platform-export-fixture\.mjs/);
  assert.doesNotMatch(fixture, /path\.join\([^\n]*'dist-build-tools'|spawnSync\('pnpm'/);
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
      execFileSync(process.execPath, [generator, '--root', destination, '--target', 'android', '--revision', String(revision)]);
      const gallery = readFileSync(path.join(destination, 'records/rooms/gallery.yaml'), 'utf8');
      assert.equal(gallery, sourceGallery, 'App version update must not silently alter gameplay');
      const manifest = readFileSync(path.join(destination, 'project.yaml'), 'utf8');
      assert.match(manifest, new RegExp(`versionName: 2026-10-09\\.${revision}`));
    }
  } finally {
    rmSync(root, { recursive: true, force: true });
  }
});

test('Editor CI exercises the native Project compiler through a cold Runtime Package export', () => {
  const editor = job('editor');
  const compile = step(editor, 'Verify native cold Project compilation and Runtime Package export');
  assert.match(compile, /NOVELTEA_CLI_PATH/);
  assert.match(compile, /--no-daemon/);
  assert.match(compile, /package export/);
  assert.match(compile, /unzip -t/);
  assert.doesNotMatch(compile, /project:compile|compiled-project-golden|dist-build-tools/);
  const emulator = readFileSync(
    new URL('../../.github/android-emulator-smoke.sh', import.meta.url),
    'utf8',
  );
  assert.match(emulator, /check_materialized_package 'Initial APK' "\$package_sha_v1"/);
  assert.match(emulator, /check_materialized_package 'Updated APK' "\$package_sha_v2"/);
  assert.doesNotMatch(emulator, /\$before" != "\$after|\$package_sha_v1" != "\$package_sha_v2/);
});

test('Editor CI builds and supplies its own native authoring addon before distribution', () => {
  const editor = job('editor');
  assert.ok(
    editor.includes(
      'NOVELTEA_AUTHORING_NODE_ADDON: ${{ github.workspace }}/build/native-authoring-host/noveltea-authoring-node.node',
    ),
  );
  const dependencies = step(editor, 'Install dependencies');
  const buildAddon = step(editor, 'Build native Project authoring addon');
  const distribution = step(editor, 'Build and verify portable stage');
  assert.match(buildAddon, /node editor\/scripts\/build-native-authoring-addon\.mjs --addon-only/);
  assert.ok(editor.indexOf(dependencies) < editor.indexOf(buildAddon));
  assert.ok(editor.indexOf(buildAddon) < editor.indexOf(distribution));
  assert.doesNotMatch(editor, /needs: \[[^\]]*native-authoring-hosts/);
});

test('Editor CI builds and verifies the real native worker before running addon-backed tests', () => {
  const editor = job('editor');
  const addon = step(editor, 'Build native Project authoring addon');
  const build = step(editor, 'Build');
  const worker = step(editor, 'Verify native authoring worker bundle before tests');
  const tests = step(editor, 'Test');
  assert.match(build, /pnpm -C editor run build/);
  assert.match(worker, /test -s editor\/dist-electron\/authoring-worker\/native-authoring-worker\.cjs/);
  assert.ok(editor.indexOf(addon) < editor.indexOf(build));
  assert.ok(editor.indexOf(build) < editor.indexOf(worker));
  assert.ok(editor.indexOf(worker) < editor.indexOf(tests));
  const viteConfig = readFileSync(new URL('../../editor/vite.config.ts', import.meta.url), 'utf8');
  assert.match(
    viteConfig,
    /'compile:electron':\s*\{[\s\S]*?output: \[[\s\S]*?'dist-electron\/authoring-worker\/\*\*'/,
  );
});

test('editor bundle validation requires distributed outputs, not retired Project compilers', () => {
  const validator = readFileSync(
    new URL('../../editor/scripts/validate-bundle-policy.mjs', import.meta.url),
    'utf8',
  );
  assert.match(validator, /main\.cjs/);
  assert.match(validator, /preload\.cjs/);
  assert.doesNotMatch(validator, /requiredOutputs\.compiler|requiredOutputs\.goldens|fixtureRoot/);
  assert.match(validator, /build-only producer leaked into distributed tools/);
});

test('fetched LIEF is host-only Windows PE tooling, never a player dependency', () => {
  const inventory = JSON.parse(
    readFileSync(new URL('../../cmake/player-license-sources.json', import.meta.url), 'utf8'),
  );
  assert.equal(inventory.fetched.noveltea_lief.player, false);
  assert.match(editorToolCmake, /target_link_libraries\(noveltea_cli_windows_pe PUBLIC LIEF::LIEF\)/);
  assert.match(
    editorToolCmake,
    /target_link_libraries\(noveltea_cli_windows_pe PUBLIC LIEF::LIEF\)\s+if\(WIN32\)\s+(?:#.*\n\s+)*target_link_libraries\(noveltea_cli_windows_pe PUBLIC ws2_32\)\s+endif\(\)/,
  );
  assert.match(
    readFileSync(new URL('../../cmake/generate-player-template-metadata.mjs', import.meta.url), 'utf8'),
    /if \(rule\.player === false \|\| \(rule\.devtoolsOnly && !devtools\)\) continue;/,
  );
});

test('desktop Release installs Editor dependencies before running real export acceptance on verified bytes', () => {
  const desktop = releaseJob('desktop-hosts');
  const pnpm = step(desktop, 'Install root JS dependencies for native export acceptance');
  const node = step(desktop, 'Set up Node.js for platform certification');
  const deps = step(desktop, 'Install pinned workspace packages');
  const restore = step(desktop, 'Restore and authenticate exact platform player candidate');
  const run = step(desktop, 'Finalize and launch Windows portable export');
  assert.match(pnpm, /pnpm\/action-setup@v6/);
  assert.match(node, /node-version-file: \.node-version/);
  assert.match(deps, /pnpm install --frozen-lockfile/);
  assert.ok(desktop.indexOf(pnpm) < desktop.indexOf(node));
  assert.ok(desktop.indexOf(node) < desktop.indexOf(deps));
  assert.ok(desktop.indexOf(deps) < desktop.indexOf(restore));
  assert.ok(desktop.indexOf(restore) < desktop.indexOf(run));
  assert.doesNotMatch(desktop, /cmake --build/);
});

test('native gcov preserves atomic counters and debuggability without forcing -O0', () => {
  assert.match(nativeCoverageCmake, /--coverage -fprofile-update=atomic -Og -g/);
  assert.doesNotMatch(nativeCoverageCmake, /target_compile_options\([^\n]* -O0/);
  assert.match(nativeCoverageCmake, /target_link_options\([^\n]*--coverage/);
});

test('release certification obtains evidence from real native exports, never retired integration tests', () => {
  assert.doesNotMatch(releaseWorkflow, /platform-export-canonical-integration\.test\.ts/);
  const desktop = releaseJob('desktop-hosts');
  assert.match(desktop, /NOVELTEA_CANONICAL_EVIDENCE_OUTPUT:/);
  assert.match(desktop, /tests\/native_cli\/(?:linux|windows)_release_smoke\.py/);
  const macos = releaseJob('macos-certify');
  assert.match(macos, /tests\/native_cli\/macos_release_smoke\.py/);
  assert.match(macos, /NOVELTEA_CANONICAL_EVIDENCE_OUTPUT:/);
  const web = releaseJob('web');
  assert.match(web, /noveltea-release-native-cli-linux-x64/);
  assert.match(web, /native-web-threads-nested/);
  assert.match(web, /NOVELTEA_CANONICAL_EVIDENCE_OUTPUT=.*canonical-web-single-nested-fixture-evidence\.json/);
  assert.match(web, /--case threads-root:\/:dist\/native-web-threads/);
  const android = releaseJob('android');
  assert.match(android, /native-canonical-export-evidence\.mjs/);
  assert.match(android, /canonical-android-arm64-fixture-evidence\.json/);
  assert.match(android, /canonical-android-x86_64-fixture-evidence\.json/);
});

test('macOS Release restores independent exact Build CLI and player artifacts, then certifies both', () => {
  const desktop = releaseJob('desktop-hosts');
  const cli = releaseJob('macos-cli');
  const certify = releaseJob('macos-certify');
  const inventory = releaseJob('release-inventory');
  const editor = releaseJob('desktop-editor');
  assert.match(desktop, /candidate: macos-player-arm64-release/);
  assert.match(desktop, /candidate: macos-player-arm64-devtools/);
  assert.match(desktop, /build-run-id:/);
  assert.match(cli, /runs-on: macos-26/);
  assert.match(cli, /candidate: macos-release-cli-arm64/);
  assert.doesNotMatch(cli, /noveltea:build|cmake --build/);
  assert.match(cli, /noveltea-release-host-cli-macos-arm64/);
  assert.match(cli, /noveltea-release-native-cli-macos-arm64/);
  assert.match(certify, /needs: \[release-metadata, desktop-hosts, macos-cli\]/);
  assert.match(certify, /noveltea-release-macos-player-build/);
  assert.match(certify, /noveltea-release-host-cli-macos-arm64/);
  assert.match(certify, /noveltea-release-native-cli-macos-arm64/);
  assert.match(certify, /tests\/native_cli\/macos_release_smoke\.py/);
  assert.match(certify, /noveltea-platform-certification-macos-arm64-/);
  assert.match(certify, /noveltea-desktop-host-macos-arm64-/);
  assert.match(editor, /macos-cli/);
  assert.match(inventory, /macos-certify/);
});

test('native release certification uses private short macOS broker sockets and native daemon evidence', () => {
  const broker = readFileSync(
    new URL('../../tools/editor_tool/tooling_daemon_broker.cpp', import.meta.url),
    'utf8',
  );
  const daemon = readFileSync(
    new URL('../../editor/scripts/certify-native-daemon-validation.mjs', import.meta.url),
    'utf8',
  );
  assert.match(broker, /#if defined\(__APPLE__\)\s+const auto fallback =\s+std::filesystem::path\("\/tmp"\)/);
  assert.match(broker, /nested\.string\(\)\.size\(\) \+ socket_suffix_bytes < sizeof\(sockaddr_un::sun_path\)/);
  assert.match(broker, /ensure_private_runtime_directory\(fallback\)/);
  assert.match(daemon, /engineeringCounters\?\.exactResultHits/);
  assert.match(daemon, /started\.engineeringCounters !== undefined/);
  assert.match(daemon, /verify\(execute\(argv\), invalidOracle\)/);
  assert.doesNotMatch(daemon, /filter\(\(line\) => line\.startsWith\('\[native-disk-validation\]/);
});

test('release CLI inspection certification validates native JSON rather than retired stderr witnesses', () => {
  const script = readFileSync(
    new URL('../../editor/scripts/certify-native-cli-commands.mjs', import.meta.url),
    'utf8',
  );
  assert.match(script, /function comparePublic\(argv\)/);
  assert.match(script, /assert\.deepEqual\(result, expected/);
  assert.match(script, /assert\.equal\(result\.record\?\.id, id/);
  assert.match(script, /assert\.ok\(Array\.isArray\(result\.usages\)/);
  assert.match(script, /assert\.equal\(result\.dryRun, true\)/);
  assert.match(script, /Native daemon and direct Project archives differ/);
  assert.doesNotMatch(script, /startsWith\('\[native-cli-/);
});

test('native macOS release smoke checks the C++ exporter and its published manifest artifact', () => {
  const smoke = readFileSync(
    new URL('../../tests/native_cli/macos_release_smoke.py', import.meta.url),
    'utf8',
  );
  assert.match(smoke, /command = \[str\(cli\), '--no-daemon', '--json'/);
  assert.match(smoke, /published\['artifacts'\]/);
  assert.match(smoke, /manifest_file\.is_file\(\)/);
  assert.match(smoke, /check_launch\(executable, unrelated, environment\)/);
  assert.match(smoke, /codesign.*--verify/);
});

test('canonical release notices follow the actual packaged Asset inventory', () => {
  const evidence = readFileSync(
    new URL('../../scripts/native-canonical-export-evidence.mjs', import.meta.url),
    'utf8',
  );
  assert.match(evidence, /compiled\.resources\.assets\.map\(\(asset\) => asset\.id\)/);
  assert.match(evidence, /attachment\.purpose === 'distribution-notice'/);
  assert.match(evidence, /actualNotices\.size === expectedNotices\.size/);
  assert.match(evidence, /Project license notice digest does not match packaged bytes/);
  assert.doesNotMatch(evidence, /notices\.notices\?\.length === 3/);
});

test('unsigned Android release AAB checks derived APK identity without imposing debug signing', () => {
  const nativeAndroid = readFileSync(
    new URL('../../tools/editor_tool/native_cli_platform_stage.cpp', import.meta.url),
    'utf8',
  );
  assert.match(nativeAndroid, /android-bundletool-identity-invalid/);
  assert.match(nativeAndroid, /android-bundletool-signature-invalid/);
  assert.match(
    nativeAndroid,
    /\(settings\.signing_requested \|\| flavor == "debug"\) &&\s*!verify_apk_signature\(derived\)/,
  );
});

test('Android libpng source is checksum-pinned for player-template provenance', () => {
  const declaration = [...rootCmake.matchAll(/(?:noveltea_)?FetchContent_Declare\(\s*([\w.]+)([\s\S]*?)\n\s*\)/gi)]
    .find((match) => match[1] === 'libpng');
  assert.ok(declaration, 'Missing libpng source declaration');
  assert.match(declaration[2], /\bURL_HASH SHA256=[a-f0-9]{64}\b/);
});

test('sanitizer passes partition GPU smoke tests without disabling engine leak checks', () => {
  const sanitizer = extendedJob('linux-sanitize');
  const strict = step(sanitizer, 'Run strict ASan, LeakSanitizer, UBSan, and parser fuzz smoke tests');
  const gpu = step(sanitizer, 'Run GPU smoke tests under ASan and UBSan');
  assert.equal(field(strict, 'ASAN_OPTIONS'), 'detect_leaks=1:halt_on_error=1');
  assert.equal(field(gpu, 'ASAN_OPTIONS'), 'detect_leaks=0:halt_on_error=1');
  assert.equal(field(gpu, 'UBSAN_OPTIONS'), 'halt_on_error=1:print_stacktrace=1');
  const strictSelection = /-L '([^']+)'/.exec(strict)?.[1];
  const included = /-R '([^']+)'/.exec(gpu)?.[1];
  assert.equal(strictSelection, '^(asan-smoke|fuzz-smoke)$');
  assert.ok(included, 'GPU smoke tests must select their own explicit test family');
  assert.doesNotMatch(strict, /-E '([^']+)'/);
  assert.match(nativeAuthoringCmake, /PROPERTIES LABELS "asan-smoke"/);
  const selection = new RegExp(included);
  for (const name of ['noveltea_native_video_texture_smoke', 'noveltea_presentation_readback_capture',
    'noveltea_rmlui_readback_verify', 'noveltea_sandbox_runtime_video_smoke']) {
    assert.ok(selection.test(name), `${name} must run in the GPU pass`);
  }
  for (const name of ['noveltea_asset_residency_matrix', 'noveltea_parser_fuzz_smoke',
    'noveltea_structured_prefetch']) {
    assert.ok(!selection.test(name), `${name} must retain strict leak detection`);
  }
});

test('CI leaves compile concurrency automatic while serializing heavyweight Linux links', () => {
  assert.doesNotMatch(workflow, /CMAKE_BUILD_PARALLEL_LEVEL:/);
  assert.doesNotMatch(workflow, /VCPKG_MAX_CONCURRENCY:/);
  assert.doesNotMatch(workflow, /-DCMAKE_JOB_POOLS=|-DCMAKE_JOB_POOL_LINK=/);

  const presets = new Map(cmakePresets.configurePresets.map((preset) => [preset.name, preset]));
  for (const name of ['linux-debug', 'linux-release']) {
    const preset = presets.get(name);
    assert.ok(preset, `Missing CMake preset ${name}`);
    assert.equal(preset.cacheVariables.CMAKE_JOB_POOLS, 'link_pool=1');
    assert.equal(preset.cacheVariables.CMAKE_JOB_POOL_LINK, 'link_pool');
  }
  assert.equal(presets.get('linux-sanitize')?.inherits, 'linux-debug');
  assert.match(releaseWorkflow, /preset: linux-release/);
  assert.doesNotMatch(step(job('linux-native-build'), 'Build'), /--parallel|\s-j\d*/);
});


test('Linux native coverage reserves runner disk before its instrumented build', () => {
  const build = coverageJob('native');
  const reclaim = step(build, 'Reclaim disk for native coverage build');
  assert.match(reclaim, /bash scripts\/ci\/reclaim-native-disk\.sh 85/);
  assert.match(step(job('linux-native-build'), 'Reclaim unused toolchains before Linux native build'),
    /bash scripts\/ci\/reclaim-native-disk\.sh 80/);
  assert.ok(
    build.indexOf('Reclaim disk for native coverage build') <
      build.indexOf('Set up vcpkg'),
    'unrelated runner toolchains must be removed before native dependencies',
  );
});

test('Android Release recovers all three Build native ABIs after reclaim, then runs real APK/AAB export certification', () => {
  const android = releaseJob('android');
  const reclaim = step(android, 'Reclaim disk for Android package/export smoke');
  const restore = step(android, 'Restore authenticated optimized ARM64 standard native package');
  const diagnostic = step(android, 'Restore independently verified x86_64 Debug ABI-only diagnostic template');
  assert.match(reclaim, /sudo rm -rf \/usr\/share\/dotnet \/opt\/ghc/);
  assert.match(reclaim, /\/opt\/hostedtoolcache\/CodeQL/);
  assert.ok(android.indexOf(reclaim) < android.indexOf(restore));
  assert.match(diagnostic, /stage: diagnose/);
  for (const candidate of ['android-player-arm64-release', 'android-player-arm64-devtools', 'android-player-x64-debug'])
    assert.ok(android.includes('candidate: '+candidate));
  assert.match(android, /verify-android-load-alignment\.mjs/);
  assert.match(android, /:app:assembleRelease|--flavor release --variant devtools --artifact both/);
  assert.doesNotMatch(android, /cmake --build|Build unsigned Android player template source/);
});

test('Linux packaged editor smoke uses an isolated X11 desktop and session bus', () => {
  assert.match(editorPackageSmoke, /'dbus-run-session'/);
  assert.match(editorPackageSmoke, /'xvfb-run'/);
  assert.match(editorPackageSmoke, /'--disable-gpu'/);
  assert.match(editorPackageSmoke, /'--ozone-platform=x11'/);
});

test('Android SDK installation retries a broken NDK archive without preserving incomplete packages', () => {
  const script = fileURLToPath(new URL('../../scripts/ci/install-android-sdk-packages.sh', import.meta.url));
  const install = step(extendedJob('android-cooperative'), 'Install Android SDK packages');
  assert.match(install, /scripts\/ci\/install-android-sdk-packages\.sh/);
  assert.equal(
    (workflow + extendedWorkflow).match(/run: scripts\/ci\/install-android-sdk-packages\.sh/g)?.length,
    2,
    'Android and Extended jobs share the same archive integrity policy',
  );
  const root = mkdtempSync(path.join(tmpdir(), 'noveltea-android-sdk-retry-'));
  try {
    const cmdline = path.join(root, 'cmdline-tools/latest/bin');
    const mockBin = path.join(root, 'bin');
    mkdirSync(cmdline, { recursive: true });
    mkdirSync(mockBin);
    const manager = path.join(cmdline, 'sdkmanager');
    writeFileSync(manager, `#!/usr/bin/env bash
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
`);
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
