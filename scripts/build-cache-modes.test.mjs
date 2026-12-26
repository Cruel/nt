import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';
import test from 'node:test';

const modulePath = fileURLToPath(new URL('../cmake/NovelTeaLocalBuild.cmake', import.meta.url));
const toolsAvailable = ['cmake', 'ninja', 'ccache', 'cc', 'c++'].every(tool =>
    spawnSync(tool, ['--version'], { stdio: 'ignore' }).status === 0);

test('automatic compiler caching is independent of build mode and respects caller overrides', {
    skip: process.platform !== 'linux' || !toolsAvailable || 'CI' in process.env ||
        'GITHUB_ACTIONS' in process.env,
}, t => {
    const root = mkdtempSync(join(tmpdir(), 'noveltea-ccache-modes-'));
    t.after(() => rmSync(root, { recursive: true, force: true }));
    const env = Object.fromEntries(Object.entries(process.env).filter(([key]) =>
        !key.startsWith('CCACHE_') && !/^CMAKE_(C|CXX)_COMPILER_LAUNCHER$/.test(key)));
    const config = join(root, 'ccache.conf');
    writeFileSync(config, 'max_size = 1G\n');
    Object.assign(env, { CCACHE_DIR: join(root, 'cache'), CCACHE_CONFIGPATH: config });

    function run(command, args, overrides = {}) {
        const result = spawnSync(command, args, { cwd: root, env: { ...env, ...overrides }, encoding: 'utf8' });
        assert.equal(result.status, 0, `${command} ${args.join(' ')}\n${result.stdout}\n${result.stderr}`);
        return result.stdout;
    }
    const sources = ['a', 'b'].map(name => join(root, name));
    for (const source of sources) {
        mkdirSync(source);
        writeFileSync(join(source, 'CMakeLists.txt'), `cmake_minimum_required(VERSION 3.24)
project(cache_modes LANGUAGES C CXX)
include("${modulePath}")
if(COMMAND noveltea_enable_private_thin_archives)
    noveltea_enable_private_thin_archives()
endif()
add_library(probe STATIC probe.c probe.cpp)
if(NOVELTEA_ENABLE_SANITIZERS)
    target_compile_options(probe PRIVATE -fsanitize=address,undefined)
endif()
if(NOVELTEA_ENABLE_COVERAGE)
    target_compile_options(probe PRIVATE --coverage)
endif()
file(GENERATE OUTPUT "\${CMAKE_BINARY_DIR}/launchers.txt"
    CONTENT "\${CMAKE_C_COMPILER_LAUNCHER}\n\${CMAKE_CXX_COMPILER_LAUNCHER}\n")
`);
        writeFileSync(join(source, 'probe.c'), 'int c_probe(int x) { return x + 1; }\n');
        writeFileSync(join(source, 'probe.cpp'), 'int cpp_probe(int x) { return x + 2; }\n');
    }
    const configure = (source, mode, args = [], overrides = {}) => {
        const build = join(source, 'build', mode);
        run('cmake', ['-S', source, '-B', build, '-G', 'Ninja', ...args], overrides);
        return build;
    };
    function stats() {
        const entries = Object.fromEntries(run('ccache', ['--print-stats']).trim().split('\n')
            .map(line => line.split(/\s+/)));
        return { hits: Number(entries.direct_cache_hit) + Number(entries.preprocessed_cache_hit),
            misses: Number(entries.cache_miss) };
    }
    for (const [mode, args] of [
        ['release', ['-DCMAKE_BUILD_TYPE=Release']],
        ['sanitizer', ['-DCMAKE_BUILD_TYPE=Debug', '-DNOVELTEA_ENABLE_SANITIZERS=ON',
            '-DCMAKE_C_FLAGS_DEBUG=-O1 -g1', '-DCMAKE_CXX_FLAGS_DEBUG=-O1 -g1']],
        ['coverage', ['-DCMAKE_BUILD_TYPE=Debug', '-DNOVELTEA_ENABLE_COVERAGE=ON']],
    ]) {
        const builds = sources.map(source => configure(source, mode, args));
        for (const build of builds) {
            const launchers = readFileSync(join(build, 'launchers.txt'), 'utf8');
            assert.match(launchers, /CCACHE_NOHARDLINK=1/);
            assert.ok(!readFileSync(join(build, 'build.ninja'), 'utf8').includes('-gsplit-dwarf'));
        }
        run('ccache', ['--zero-stats']);
        run('cmake', ['--build', builds[0]]);
        assert.deepEqual(stats(), { hits: 0, misses: 2 });
        // GCC coverage embeds per-build .gcda paths. Rebuilding in place
        // tests cache reuse without requiring relocatable coverage profiles.
        const warm = mode === 'coverage' ? builds[0] : builds[1];
        if (mode === 'coverage') {
            run('cmake', ['--build', warm, '--target', 'clean']);
        }
        run('ccache', ['--zero-stats']);
        run('cmake', ['--build', warm]);
        assert.deepEqual(stats(), { hits: 2, misses: 0 });
        const log = join(warm, 'reports', 'ccache.stats');
        assert.ok(existsSync(log), 'per-build statistics must be recorded');
        assert.match(readFileSync(log, 'utf8'), /direct_cache_hit|preprocessed_cache_hit/);
    }
    for (const [name, args, overrides] of [
        ['disabled', ['-DNOVELTEA_LOCAL_CCACHE=OFF'], {}],
        ['ci', [], { CI: 'true' }],
        ['actions', [], { GITHUB_ACTIONS: 'true' }],
    ]) {
        const build = configure(sources[0], name, ['-DCMAKE_BUILD_TYPE=Release', ...args], overrides);
        assert.equal(readFileSync(join(build, 'launchers.txt'), 'utf8').trim(), '');
    }
    const ciDebug = configure(sources[0], 'ci-debug', ['-DCMAKE_BUILD_TYPE=Debug'], { CI: 'true' });
    assert.equal(readFileSync(join(ciDebug, 'launchers.txt'), 'utf8').trim(), '');
    const ciDebugNinja = readFileSync(join(ciDebug, 'build.ninja'), 'utf8');
    const ciDebugRules = readFileSync(join(ciDebug, 'CMakeFiles', 'rules.ninja'), 'utf8');
    assert.ok(!ciDebugNinja.includes('-gsplit-dwarf'), 'CI Debug must keep split DWARF local-only');
    assert.ok(!ciDebugNinja.includes('-gz='), 'CI Debug must keep debug compression local-only');
    assert.match(ciDebugRules, /\bqcT\b/, 'CI Debug private builds should use thin archives');
    const ciProducer = configure(sources[0], 'ci-debug-producer',
        ['-DCMAKE_BUILD_TYPE=Debug', '-DNOVELTEA_LOCAL_CACHE_PRODUCER=bgfx'], { CI: 'true' });
    assert.ok(!readFileSync(join(ciProducer, 'CMakeFiles', 'rules.ninja'), 'utf8').includes('qcT'),
        'published local-cache producers must never use thin archives');
    const explicit = configure(sources[0], 'explicit', ['-DCMAKE_BUILD_TYPE=Release',
        '-DCMAKE_C_COMPILER_LAUNCHER=', '-DCMAKE_CXX_COMPILER_LAUNCHER=custom-launcher']);
    assert.equal(readFileSync(join(explicit, 'launchers.txt'), 'utf8'), '\ncustom-launcher\n');

    const toolchains = [];
    const emsdk = process.env.EMSDK;
    if (emsdk) {
        const toolchain = join(emsdk, 'upstream', 'emscripten', 'cmake', 'Modules', 'Platform', 'Emscripten.cmake');
        if (existsSync(toolchain)) toolchains.push(['web', toolchain, []]);
    }
    const ndk = process.env.ANDROID_NDK_HOME || process.env.ANDROID_NDK_ROOT;
    if (ndk) {
        const toolchain = join(ndk, 'build', 'cmake', 'android.toolchain.cmake');
        if (existsSync(toolchain)) toolchains.push(['android', toolchain,
            ['-DANDROID_ABI=arm64-v8a', '-DANDROID_PLATFORM=android-24']]);
    }
    for (const [name, toolchain, extra] of toolchains) {
        for (const configuration of ['Release', 'Debug']) {
            const args = [`-DCMAKE_BUILD_TYPE=${configuration}`, `-DCMAKE_TOOLCHAIN_FILE=${toolchain}`, ...extra];
            const mode = `${name}-${configuration.toLowerCase()}`;
            const builds = sources.map(source => configure(source, mode, args));
            assert.match(readFileSync(join(builds[0], 'launchers.txt'), 'utf8'), /CCACHE_NOHARDLINK=1/);
            run('ccache', ['--zero-stats']);
            run('cmake', ['--build', builds[0]]);
            assert.deepEqual(stats(), { hits: 0, misses: 2 });
            // Web debug paths must relocate between worktrees. Android keeps
            // its SDK debugger's existing absolute source-path contract.
            const warm = configuration === 'Debug' && name === 'android' ? builds[0] : builds[1];
            if (warm === builds[0]) run('cmake', ['--build', warm, '--target', 'clean']);
            run('ccache', ['--zero-stats']);
            run('cmake', ['--build', warm]);
            assert.deepEqual(stats(), { hits: 2, misses: 0 });
            t.diagnostic(`${mode}: two cold misses, two warm hits`);
        }
    }

    // The NDK may be absent on a development host. A header-free Clang
    // cross-compile still checks that Android target triples do not collide.
    if (['clang', 'clang++'].every(tool =>
        spawnSync(tool, ['--version'], { stdio: 'ignore' }).status === 0)) {
        for (const triple of ['aarch64-linux-android24', 'x86_64-linux-android24']) {
            const args = ['-DCMAKE_BUILD_TYPE=Release', '-DCMAKE_SYSTEM_NAME=Generic',
                '-DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY',
                '-DCMAKE_C_COMPILER=clang', '-DCMAKE_CXX_COMPILER=clang++',
                `-DCMAKE_C_COMPILER_TARGET=${triple}`, `-DCMAKE_CXX_COMPILER_TARGET=${triple}`];
            const builds = sources.map(source => configure(source, triple, args));
            run('ccache', ['--zero-stats']);
            run('cmake', ['--build', builds[0]]);
            assert.deepEqual(stats(), { hits: 0, misses: 2 });
            run('ccache', ['--zero-stats']);
            run('cmake', ['--build', builds[1]]);
            assert.deepEqual(stats(), { hits: 2, misses: 0 });
            t.diagnostic(`${triple}: separate cache entries, two warm hits`);
        }
    }
});
