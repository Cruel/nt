import assert from 'node:assert/strict';
import { spawn, spawnSync } from 'node:child_process';
import { mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';
import test from 'node:test';

const modulePath = fileURLToPath(new URL('../cmake/NovelTeaLocalBuild.cmake', import.meta.url));
const toolsAvailable = ['cmake', 'ninja', 'ccache', 'gdb', 'cc', 'c++'].every(tool =>
    spawnSync(tool, ['--version'], { stdio: 'ignore' }).status === 0);

test('local ccache shares split DWARF across concurrent builds without losing source debugging', {
    skip: process.platform !== 'linux' || !toolsAvailable || 'CI' in process.env ||
        'GITHUB_ACTIONS' in process.env,
}, async t => {
    const root = mkdtempSync(join(tmpdir(), 'noveltea-ccache-debug-'));
    t.after(() => rmSync(root, { recursive: true, force: true }));
    const config = join(root, 'ccache.conf');
    writeFileSync(config, 'max_size = 1G\n');
    const env = Object.fromEntries(Object.entries(process.env).filter(([key]) => !key.startsWith('CCACHE_')));
    Object.assign(env, { CCACHE_DIR: join(root, 'cache'), CCACHE_CONFIGPATH: config });
    delete env.CMAKE_C_COMPILER_LAUNCHER;
    delete env.CMAKE_CXX_COMPILER_LAUNCHER;

    function run(command, args, cwd = root) {
        const result = spawnSync(command, args, { cwd, env, encoding: 'utf8' });
        assert.equal(result.status, 0, `${command} ${args.join(' ')}\n${result.stdout}\n${result.stderr}`);
        return result.stdout;
    }

    function build(source) {
        run('cmake', ['--build', join(source, 'build', 'linux-debug')]);
    }

    function hits() {
        const stats = Object.fromEntries(run('ccache', ['--print-stats']).trim().split('\n')
            .map(line => line.split(/\s+/)));
        return Number(stats.direct_cache_hit) + Number(stats.preprocessed_cache_hit);
    }

    const trees = ['a', 'b'].map(name => join(root, name));
    for (const source of trees) {
        mkdirSync(source);
        writeFileSync(join(source, 'CMakeLists.txt'), `cmake_minimum_required(VERSION 3.24)
project(cache_debug_probe LANGUAGES C CXX)
include("${modulePath}")
noveltea_enable_private_thin_archives()
add_library(probe_lib STATIC probe.cpp)
add_executable(probe main.cpp)
target_link_libraries(probe PRIVATE probe_lib)
`);
        writeFileSync(join(source, 'probe.cpp'), 'int probe(int x) {\n    int local = x + 5;\n    return local;\n}\n');
        writeFileSync(join(source, 'main.cpp'), 'int probe(int);\nint main() { return probe(7) == 12 ? 0 : 1; }\n');
        const output = run('cmake', ['-S', source, '-B', join(source, 'build', 'linux-debug'),
            '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Debug']);
        assert.match(output, /worktree-relative debug paths/);
        assert.match(output, /split=1/);
    }
    run('ccache', ['--zero-stats']);
    build(trees[0]);
    assert.equal(hits(), 0);
    build(trees[1]);
    assert.equal(hits(), 2);

    const object = source => join(source, 'build', 'linux-debug', 'CMakeFiles', 'probe_lib.dir', 'probe.cpp.o');
    const dwo = source => object(source).replace(/\.o$/, '.dwo');
    assert.deepEqual(readFileSync(dwo(trees[0])), readFileSync(dwo(trees[1])));
    for (const source of trees) {
        // Force two simultaneous consumers of the same warm cache entries.
        for (const path of [object(source), dwo(source)]) rmSync(path);
    }
    run('ccache', ['--zero-stats']);
    await Promise.all(trees.map(source => new Promise((resolve, reject) => {
        const child = spawn('cmake', ['--build', join(source, 'build', 'linux-debug')],
            { cwd: root, env, stdio: 'inherit' });
        child.on('error', reject);
        child.on('exit', code => code === 0 ? resolve() : reject(new Error(`build exit ${code}`)));
    })));
    assert.equal(hits(), 2);
    assert.deepEqual(readFileSync(dwo(trees[0])), readFileSync(dwo(trees[1])));

    // Independent agents may edit the same translation unit differently.
    // The changed result must not replace the existing cached compilation.
    writeFileSync(join(trees[0], 'probe.cpp'), 'int probe(int x) {\n    int local = x + 6;\n    return local;\n}\n');
    run('ccache', ['--zero-stats']);
    build(trees[0]);
    assert.equal(hits(), 0);
    assert.notDeepEqual(readFileSync(object(trees[0])), readFileSync(object(trees[1])));
    assert.equal(spawnSync(join(trees[0], 'build', 'linux-debug', 'probe'), { env }).status, 1);

    // Prove that the second worktree does not rely on the original source or
    // DWO files. GDB starts from a third directory, with an explicit -cd.
    rmSync(trees[0], { recursive: true });
    const source = trees[1];
    const executable = join(source, 'build', 'linux-debug', 'probe');
    run(executable, []);
    const debuggerOutput = run('gdb', ['-nx', '-q', '-batch', '-cd', source,
        '-ex', 'break probe.cpp:3', '-ex', 'run', '-ex', 'print x',
        '-ex', 'print local', executable]);
    assert.match(debuggerOutput, /\$1 = 7/);
    assert.match(debuggerOutput, /\$2 = 12/);
});
