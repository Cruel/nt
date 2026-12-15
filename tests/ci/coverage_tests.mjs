import assert from 'node:assert/strict';
import { test } from 'node:test';
import { mkdtempSync, mkdirSync, readFileSync, readdirSync, rmSync, writeFileSync, existsSync, symlinkSync, readlinkSync } from 'node:fs';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { spawn, spawnSync } from 'node:child_process';
import { coverageSummary } from '../../scripts/coverage-summary.mjs';

test('native coverage artifact restores exact executable, CTest and gcov inputs without compiler objects or stale counters', () => {
  const root = mkdtempSync(path.join(tmpdir(), 'nt-coverage-artifact-'));
  const artifact = path.join(root, 'artifact');
  const build = path.join(root, 'build/linux-debug');
  const script = path.resolve('scripts/ci/coverage-build-artifact.sh');
  const reporter = path.resolve('scripts/native-coverage.mjs');
  const module = path.resolve('cmake/NovelTeaCoverage.cmake');
  const env = { ...process.env, GITHUB_SHA: 'a'.repeat(40), GITHUB_RUN_ID: '42', GITHUB_RUN_ATTEMPT: '1' };
  const execute = (command, args, extra = {}, cwd = root) =>
    spawnSync(command, args, { encoding: 'utf8', cwd, env: { ...env, ...extra } });
  const run = (command, args, extra, cwd) => {
    const result = execute(command, args, extra, cwd);
    assert.equal(result.status, 0, result.stdout + result.stderr);
    return result;
  };
  try {
    for (const dir of ['engine/src', 'cmake', 'build/prebuilt-shader-assets', 'build/prebuilt-shaderc-toolchain', 'editor/dist-electron'])
      mkdirSync(path.join(root, dir), { recursive: true });
    writeFileSync(path.join(root, 'cmake/gcovr.cfg'), readFileSync(path.resolve('cmake/gcovr.cfg')));
    writeFileSync(path.join(root, 'CMakeLists.txt'), `cmake_minimum_required(VERSION 3.24)\nproject(coverage_artifact LANGUAGES C CXX)\nenable_testing()\nadd_subdirectory(engine)\ninclude("${module}")\n`);
    writeFileSync(path.join(root, 'engine/CMakeLists.txt'), 'add_library(model STATIC src/model.cpp)\nadd_executable(noveltea src/main.cpp)\ntarget_link_libraries(noveltea PRIVATE model)\nset_target_properties(noveltea PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tools/editor_tool/native-cli")\nadd_test(NAME native_cli_probe COMMAND noveltea)\n');
    writeFileSync(path.join(root, 'engine/src/model.cpp'), 'int model(int value) { return value == 42 ? 0 : 1; }\n');
    writeFileSync(path.join(root, 'engine/src/main.cpp'), 'int model(int);\nint main(int argc, char**) { return model(argc == 1 ? 42 : 0); }\n');
    writeFileSync(path.join(root, 'build/prebuilt-shader-assets/shader.bin'), 'shader');
    writeFileSync(path.join(root, 'build/prebuilt-shaderc-toolchain/resource'), 'tool');
    writeFileSync(path.join(root, 'editor/dist-electron/driver.mjs'), 'export {};');
    run('cmake', ['-S', root, '-B', build, '-DCMAKE_BUILD_TYPE=Debug', '-DCMAKE_CXX_FLAGS_DEBUG=-g1', '-DNOVELTEA_ENABLE_COVERAGE=ON', '-DCMAKE_C_COMPILER=gcc', '-DCMAKE_CXX_COMPILER=g++']);
    run('cmake', ['--build', build]);
    run('ctest', ['--test-dir', build, '--output-on-failure', '--no-tests=error']);
    const binary = path.join(build, 'tools/editor_tool/native-cli/noveltea');
    assert.doesNotMatch(run('readelf', ['-SW', binary]).stdout, /\.debug_info\b/, 'Coverage must override inherited Debug symbols');
    const bytes = readFileSync(binary);
    const runner = path.join(build, 'tools/editor_tool/noveltea-engine-worker');
    const stagedRunner = path.join(path.dirname(binary), 'noveltea-engine-worker');
    for (const file of [runner, stagedRunner]) writeFileSync(file, bytes, { mode: 0o755 });
    writeFileSync(path.join(build, 'ci-native-shards.json'), '{"profile":"coverage"}');
    const profile = path.join(build, 'engine/CMakeFiles/model.dir/src/model.cpp');
    assert.ok(existsSync(profile + '.gcda'));
    assert.ok(existsSync(profile + '.o'));
    assert.ok(existsSync(path.join(build, 'engine/libmodel.a')));
    symlinkSync('noveltea', path.join(path.dirname(binary), 'alias'));
    writeFileSync(stagedRunner, 'different bytes', { mode: 0o755 });
    assert.notEqual(execute('bash', [script, 'pack', artifact]).status, 0);
    writeFileSync(stagedRunner, bytes, { mode: 0o755 });
    run('bash', [script, 'pack', artifact]);
    const entries = run('tar', ['-I', 'zstd --long=30', '-tf', path.join(artifact, 'native-test-build.tar.zst')]).stdout;
    assert.ok(!entries.split('\n').some(name => name.endsWith('/native-cli/noveltea-engine-worker')));
    assert.notEqual(execute('bash', [script, 'restore', artifact]).status, 0, 'Existing build must not be overlaid');
    for (const dir of ['build/linux-debug', 'build/prebuilt-shader-assets', 'build/prebuilt-shaderc-toolchain', 'editor/dist-electron'])
      rmSync(path.join(root, dir), { recursive: true });
    for (const changed of [{ GITHUB_SHA: 'b'.repeat(40) }, { GITHUB_RUN_ID: '43' }]) {
      assert.notEqual(execute('bash', [script, 'restore', artifact], changed).status, 0);
      assert.ok(!existsSync(build), 'Invalid identity must fail before extracting');
    }
    const other = path.join(root, 'other');
    mkdirSync(other);
    assert.notEqual(execute('bash', [script, 'restore', artifact], {}, other).status, 0);
    assert.ok(!existsSync(path.join(other, 'build')));
    const archive = path.join(artifact, 'native-test-build.tar.zst');
    const validArchive = readFileSync(archive);
    writeFileSync(archive, validArchive.subarray(0, validArchive.length - 1));
    assert.notEqual(execute('bash', [script, 'restore', artifact]).status, 0);
    assert.ok(!existsSync(build));
    writeFileSync(archive, validArchive);
    // A retry of a consumer can restore the same producer from attempt 1.
    run('bash', [script, 'restore', artifact], { GITHUB_RUN_ATTEMPT: '2' });
    assert.deepEqual(readFileSync(binary), bytes);
    assert.deepEqual(readFileSync(stagedRunner), bytes);
    writeFileSync(stagedRunner, 'independent file');
    assert.deepEqual(readFileSync(runner), bytes);
    assert.equal(readlinkSync(path.join(path.dirname(binary), 'alias')), 'noveltea');
    assert.ok(existsSync(profile + '.gcno'));
    assert.ok(!existsSync(profile + '.gcda'));
    assert.ok(!existsSync(profile + '.o'));
    assert.ok(!existsSync(path.join(build, 'engine/libmodel.a')));
    assert.equal(readFileSync(path.join(root, 'build/prebuilt-shader-assets/shader.bin'), 'utf8'), 'shader');
    assert.equal(readFileSync(path.join(root, 'build/prebuilt-shaderc-toolchain/resource'), 'utf8'), 'tool');
    assert.equal(readFileSync(path.join(root, 'editor/dist-electron/driver.mjs'), 'utf8'), 'export {};');
    run('ctest', ['--test-dir', build, '--output-on-failure', '--no-tests=error']);
    assert.ok(existsSync(profile + '.gcda'));
    run(process.execPath, [reporter, 'report', build, path.join(root, 'report')]);
    const report = JSON.parse(readFileSync(path.join(root, 'report/summary.json'), 'utf8'));
    assert.ok(report.line_covered > 0, 'Restored binary must generate usable coverage');
  } finally {
    rmSync(root, { recursive: true, force: true });
  }
});

test('coverage summaries retain separate tool metrics and uncovered counts without a gate', () => {
  assert.equal(coverageSummary('cpp', {
    line_total: 10, line_covered: 2, branch_total: 8, branch_covered: 0,
  }), '## C++ coverage\n\n| Metric | Covered / Total | Coverage |\n| --- | --- | --- |\n| Lines | 2 / 10 | 20.00% |\n| Branches | 0 / 8 | 0.00% |\n\nInformational hole detector; coverage does not prove behavioral correctness.\n');
  const editor = coverageSummary('editor', { total: {
    lines: { total: 10, covered: 5 }, functions: { total: 2, covered: 1 },
    branches: { total: 0, covered: 0 },
  } });
  assert.match(editor, /## Editor coverage/);
  assert.match(editor, /Functions \| 1 \/ 2 \| 50.00%/);
  assert.match(editor, /Branches \| 0 \/ 0 \| n\/a/);
  assert.match(coverageSummary('cpp', {
    line_total: 10, line_covered: 2, branch_total: 8, branch_covered: 0,
  }, 'Feature Lab'), /## C\+\+ coverage — Feature Lab/);
});

test('native suite snapshots remain independent and merge their coverage union', async () => {
  const root = mkdtempSync(path.join(tmpdir(), 'nt-coverage-'));
  const build = path.join(root, 'build');
  const module = path.resolve('cmake/NovelTeaCoverage.cmake');
  const reporter = path.resolve('scripts/native-coverage.mjs');
  const config = readFileSync(path.resolve('cmake/gcovr.cfg'), 'utf8');
  const run = (command, args) => {
    const result = spawnSync(command, args, { encoding: 'utf8', cwd: root });
    assert.equal(result.status, 0, result.stdout + result.stderr);
    return result;
  };
  try {
    for (const directory of ['engine/src', 'deps', 'cmake']) mkdirSync(path.join(root, directory), { recursive: true });
    writeFileSync(path.join(root, 'cmake/gcovr.cfg'), config);
    writeFileSync(path.join(root, 'CMakeLists.txt'), `cmake_minimum_required(VERSION 3.24)\nproject(coverage LANGUAGES C CXX)\nset(CMAKE_EXPORT_COMPILE_COMMANDS ON)\nadd_subdirectory(deps)\nadd_subdirectory(engine)\ninclude("${module}")\n`);
    writeFileSync(path.join(root, 'deps/CMakeLists.txt'), 'add_library(dependency STATIC dep.cpp)\n');
    writeFileSync(path.join(root, 'deps/dep.cpp'), 'int dependency() { return 0; }\n');
    writeFileSync(path.join(root, 'engine/CMakeLists.txt'), 'add_library(model STATIC src/model.cpp)\nadd_executable(probe src/main.cpp)\ntarget_link_libraries(probe PRIVATE model dependency)\n');
    // Different branch results must remain observable even at -Og: an
    // optimizer is allowed to remove branches with identical outcomes.
    writeFileSync(path.join(root, 'engine/src/model.cpp'), 'int model(int value) {\n  if (value < 0) return 1;\n  if (value > 0) return 2;\n  return 0;\n}\n');
    // Exercise the same startup isolation helper used by the real native CLI,
    // rather than reproducing the per-process path convention in JavaScript.
    const isolationHeader = path.resolve('tools/editor_tool/native_cli_gcov_isolation.hpp');
    writeFileSync(path.join(root, 'engine/src/main.cpp'),
      `#include "${isolationHeader}"\nint model(int);\nint main(int argc, char**) {\n  noveltea::cli::isolate_native_cli_gcov_process();\n  return model(argc > 2 ? -1 : argc > 1 ? 0 : 1) == 1 ? 1 : 0;\n}\n`);

    run('cmake', ['-S', root, '-B', build, '-DNOVELTEA_ENABLE_COVERAGE=ON', '-DCMAKE_C_COMPILER=gcc', '-DCMAKE_CXX_COMPILER=g++']);
    run('cmake', ['--build', build]);
    run(path.join(build, 'engine/probe'), []);
    const commands = JSON.parse(readFileSync(path.join(build, 'compile_commands.json'), 'utf8'));
    assert.match(commands.find((entry) => entry.file.endsWith('model.cpp')).command, /--coverage/);
    assert.match(commands.find((entry) => entry.file.endsWith('model.cpp')).command, /-fprofile-update=atomic/);
    assert.doesNotMatch(commands.find((entry) => entry.file.endsWith('dep.cpp')).command, /--coverage/);
    const counters = path.join(build, 'engine/CMakeFiles/model.dir/src/model.cpp.gcda');
    const notes = path.join(build, 'engine/CMakeFiles/model.dir/src/model.cpp.gcno');
    assert.ok(existsSync(counters));
    const reports = path.join(root, 'reports');
    run(process.execPath, [reporter, 'report', build, path.join(reports, 'ctest-1')]);
    const firstSnapshot = readFileSync(path.join(reports, 'ctest-1/coverage.json'), 'utf8');
    run(process.execPath, [reporter, 'reset', build]);
    assert.ok(!existsSync(counters));
    assert.ok(existsSync(notes));
    // Additional shards retain the same denominator even with no hits.
    for (const suite of ['ctest-2', 'ctest-cli-2', 'ctest-cli-3'])
      run(process.execPath, [reporter, 'report', build, path.join(reports, suite)]);
    // CTest A and CTest B must not write the same .gcda, including if the
    // first test has a late-exiting daemon. Their offline merge must retain
    // counters from both tests without introducing runtime merge errors.
    const isolated = build + '.gcov-cli';
    const isolatedRun = (name, args) => {
      const cli = spawnSync(path.join(build, 'engine/probe'), args, {
        env: { ...process.env, GCOV_PREFIX: path.join(isolated, name), GCOV_PREFIX_STRIP: '0' },
        encoding: 'utf8',
      });
      assert.equal(cli.status, 0, cli.stderr);
    };
    isolatedRun('native_cli_test_a', []);
    isolatedRun('native_cli_test_b', ['other-branch']);
    // Long-lived daemon/owner workers write to their own PID-specific
    // siblings, never the foreground CLI's per-test .gcda files. The offline
    // merger must include these process-specific roots too.
    isolatedRun('native_cli_test_a.process-99999999', ['other-branch']);
    // Multiple foreground invocations from one Python CTest may overlap and
    // exit in any order. They must not touch the shared per-test .gcda, even
    // when GCOV_PREFIX initially points to the same directory for all six.
    const concurrentRoot = path.join(isolated, 'native_cli_test_concurrent');
    const jobs = Array.from({ length: 6 }, (_, i) => new Promise((resolve, reject) => {
      const child = spawn(path.join(build, 'engine/probe'), i % 2 ? ['other-branch'] : [], {
        env: {
          ...process.env,
          NOVELTEA_NATIVE_CLI_GCOV_ROOT: concurrentRoot,
          GCOV_PREFIX: concurrentRoot,
          GCOV_PREFIX_STRIP: '0',
        },
        stdio: 'ignore',
      });
      child.on('error', reject);
      child.on('close', (code) => code === 0 ? resolve() : reject(new Error(`probe exited ${code}`)));
    }));
    await Promise.all(jobs);
    const privateRoots = readdirSync(isolated).filter((name) =>
      /^native_cli_test_concurrent\.process-[1-9][0-9]*$/.test(name));
    assert.equal(privateRoots.length, 6);
    assert.ok(!existsSync(path.join(concurrentRoot, build.replace(/^\/+/, ''),
      'engine/CMakeFiles/model.dir/src/model.cpp.gcda')));
    for (const name of privateRoots) {
      assert.ok(existsSync(path.join(isolated, name, build.replace(/^\/+/, ''),
        'engine/CMakeFiles/model.dir/src/model.cpp.gcda')));
    }

    // Simulate an instrumented detached owner that is still alive when its
    // CTest has finished. Its profile does not exist until the process exits.
    // Snapshotting immediately silently omits this coverage; a snapshot
    // during a real daemon's libgcov exit can corrupt the file instead.
    const late = spawn('bash', ['-c',
      'export GCOV_PREFIX="$GCOV_ROOT/native_cli_test_late.process-$$"; sleep 0.4; exec "$1" "$2"',
      '_', path.join(build, 'engine/probe'), 'other-branch'], {
      env: { ...process.env, GCOV_ROOT: isolated, GCOV_PREFIX_STRIP: '0' },
      stdio: 'ignore',
    });
    assert.ok(late.pid > 0);
    mkdirSync(path.join(isolated, `native_cli_test_late.process-${late.pid}`), {
      recursive: true,
    });
    assert.ok(!existsSync(counters));
    const redirected = path.join(isolated, 'native_cli_test_a', build.replace(/^\/+/, ''),
      'engine/CMakeFiles/model.dir/src/model.cpp.gcda');
    assert.ok(existsSync(redirected));
    assert.ok(existsSync(redirected.replace('native_cli_test_a', 'native_cli_test_b')));
    assert.ok(existsSync(redirected.replace('native_cli_test_a', 'native_cli_test_a.process-99999999')));
    // This is the failure seen when a deliberately SIGKILLed owner leaves
    // a partial gcda while libgcov flushes. Without an explicit PID inventory,
    // a successful CTest must still fail its coverage merge.
    const terminatedPid = '99999998';
    const partial = redirected.replace(
      'native_cli_test_a',
      `native_cli_test_a.process-${terminatedPid}`,
    );
    mkdirSync(path.dirname(partial), { recursive: true });
    const complete = readFileSync(redirected);
    writeFileSync(partial, complete.subarray(0, complete.length - 5));
    const diagnostics = path.join(reports, 'ctest-cli-1/diagnostics');
    const unexpected = spawnSync(process.execPath, [reporter, 'restore-isolated', build, diagnostics], {
      encoding: 'utf8',
      cwd: root,
    });
    assert.notEqual(unexpected.status, 0, 'Unexpected corrupt profiles must fail closed');
    assert.match(unexpected.stderr, /Incomplete GCC gcov profile/);
    assert.ok(!existsSync(counters), 'Failed merges cannot publish partial counters');
    const evidence = readdirSync(diagnostics).find((name) => name.endsWith('.gcda'));
    assert.ok(evidence?.startsWith(`native_cli_test_a.process-${terminatedPid}-`));
    assert.deepEqual(
      readFileSync(path.join(diagnostics, evidence)),
      readFileSync(partial),
      'The raw corrupt profile must survive for diagnosis',
    );

    const inventory = path.join(isolated, 'native_cli_test_a', 'terminated-process-pids.txt');
    writeFileSync(inventory, 'invalid\n');
    const invalidInventory = spawnSync(process.execPath, [reporter, 'restore-isolated', build], {
      encoding: 'utf8',
      cwd: root,
    });
    assert.notEqual(invalidInventory.status, 0);
    assert.match(invalidInventory.stderr, /Invalid terminated-process coverage manifest/);
    // The test and the broker may both record the same terminated PID.
    // Duplicate positive evidence must not make the merge fail.
    writeFileSync(inventory, `${terminatedPid}\n${terminatedPid}\n`);

    const restored = run(process.execPath, [reporter, 'restore-isolated', build]);
    assert.match(restored.stdout, /Restored merged native CLI coverage from 10 isolated roots/);
    assert.ok(existsSync(counters));
    run(process.execPath, [reporter, 'report', build, path.join(reports, 'ctest-cli-1')]);
    const first = JSON.parse(readFileSync(path.join(reports, 'ctest-1/summary.json'), 'utf8'));
    const isolatedMerged = JSON.parse(readFileSync(path.join(reports, 'ctest-cli-1/summary.json'), 'utf8'));
    assert.ok(isolatedMerged.branch_covered > first.branch_covered);
    run(process.execPath, [reporter, 'reset', build]);
    run(path.join(build, 'engine/probe'), ['other-branch']);
    run(process.execPath, [reporter, 'report', build, path.join(reports, 'feature-lab')]);
    const unrelated = spawnSync(path.join(build, 'engine/probe'), ['negative', 'branch']);
    assert.equal(unrelated.status, 1);
    const mandatory = path.join(reports, 'ctest-cli-3/coverage.json');
    const mandatoryBytes = readFileSync(mandatory);
    rmSync(mandatory);
    assert.notEqual(spawnSync(process.execPath, [reporter, 'merge', reports], { cwd: root }).status, 0);
    writeFileSync(mandatory, mandatoryBytes);
    run(process.execPath, [reporter, 'merge', reports]);
    const summary = (suite) => JSON.parse(readFileSync(path.join(reports, suite, 'summary.json'), 'utf8'));
    const ctest = summary('ctest-1');
    const lab = summary('feature-lab');
    const combined = summary('combined');
    assert.equal(ctest.branch_total, lab.branch_total);
    assert.equal(combined.branch_total, ctest.branch_total);
    assert.ok(combined.branch_covered > ctest.branch_covered);
    assert.ok(combined.branch_covered > lab.branch_covered);
    assert.ok(combined.branch_covered < ctest.branch_covered + lab.branch_covered);
    assert.ok(combined.branch_covered < combined.branch_total);
    assert.equal(readFileSync(path.join(reports, 'ctest-1/coverage.json'), 'utf8'), firstSnapshot);
    for (const suite of ['ctest-1', 'ctest-cli-1', 'feature-lab', 'combined']) {
      assert.ok(existsSync(path.join(reports, suite, 'index.html')));
      const files = JSON.parse(readFileSync(path.join(reports, suite, 'coverage.json'), 'utf8')).files;
      assert.ok(files.length > 0);
      assert.ok(files.every((file) => file.file.startsWith('engine/src/')));
    }
    run('cmake', ['-S', root, '-B', build, '-DNOVELTEA_ENABLE_COVERAGE=OFF']);
    const normalCommands = JSON.parse(readFileSync(path.join(build, 'compile_commands.json'), 'utf8'));
    for (const entry of normalCommands) assert.doesNotMatch(entry.command, /--coverage/);
    const rejectedReset = spawnSync(process.execPath, [reporter, 'reset', build], { encoding: 'utf8' });
    assert.notEqual(rejectedReset.status, 0);
    assert.match(rejectedReset.stderr, /Counter reset requires a NOVELTEA_ENABLE_COVERAGE=ON build/);
    assert.ok(existsSync(counters));
  } finally {
    rmSync(root, { recursive: true, force: true });
  }
});

test('missing or malformed coverage is not silently reported as zero coverage', () => {
  assert.throws(() => coverageSummary('cpp', {}));
  assert.throws(() => coverageSummary('editor', { total: {} }));
  assert.throws(() => coverageSummary('combined', {}));
});

test('build resource monitor records diagnostics and propagates the command status', () => {
  const monitor = path.resolve('scripts/ci/monitor-build-resources.py');
  const result = spawnSync('python3', [monitor, process.execPath, '-e', 'process.exit(7)'], { encoding: 'utf8' });
  assert.equal(result.status, 7, result.stderr);
  assert.match(result.stdout, /MemAvailable:/);
  assert.match(result.stdout, /workspace disk free:/);
  assert.equal((result.stdout.match(/\[build resources\]/g) || []).length, 2);
});
