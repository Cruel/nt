import assert from 'node:assert/strict';
import { spawn, spawnSync } from 'node:child_process';
import { mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync, existsSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';
import test from 'node:test';
import { fingerprint, liveReferences, publishPackage, validatePackage } from './build-cache.mjs';

const script = fileURLToPath(new URL('./build-cache.mjs', import.meta.url));
const kind = 'bgfx';
const key = 'a'.repeat(64);

function fixture(t) {
    const root = mkdtempSync(join(tmpdir(), 'noveltea-cache-test-'));
    t.after(() => rmSync(root, { recursive: true, force: true }));
    const cache = join(root, 'cache');
    const build = join(root, 'worktree', 'build');
    mkdirSync(build, { recursive: true });
    return { root, cache, build };
}

test('an existing private build cannot switch vcpkg providers without a fresh configure', {
    skip: process.platform !== 'linux' || spawnSync('cmake', ['--version']).status !== 0 ||
        'CI' in process.env || 'GITHUB_ACTIONS' in process.env,
}, t => {
    const { root, build } = fixture(t);
    const source = join(root, 'worktree');
    const bootstrap = fileURLToPath(new URL('../cmake/NovelTeaLocalCacheBootstrap.cmake', import.meta.url));
    writeFileSync(join(build, 'CMakeCache.txt'), '# Existing private configuration\n');
    const probe = join(root, 'probe.cmake');
    writeFileSync(probe, `cmake_minimum_required(VERSION 3.24)
set(CMAKE_BINARY_DIR "${build}")
set(CMAKE_SOURCE_DIR "${source}")
set(CMAKE_BUILD_TYPE Debug)
set(NOVELTEA_LOCAL_DEPENDENCY_CACHE ON)
set(CMAKE_TOOLCHAIN_FILE "${root}/vcpkg/scripts/buildsystems/vcpkg.cmake")
set(VCPKG_TARGET_TRIPLET x64-linux-noveltea)
set(VCPKG_HOST_TRIPLET x64-linux)
set(VCPKG_OVERLAY_TRIPLETS "${source}/cmake/vcpkg-triplets")
set(VCPKG_MANIFEST_DIR "${source}")
include("${bootstrap}")
`);
    const env = { ...process.env };
    delete env.VCPKG_OVERLAY_PORTS;
    delete env.VCPKG_OVERLAY_TRIPLETS;
    delete env.VCPKG_KEEP_ENV_VARS;
    const result = spawnSync('cmake', ['-P', probe], { encoding: 'utf8', env });
    assert.notEqual(result.status, 0);
    assert.match(result.stderr, /Switching an existing private build to the shared vcpkg provider requires\s+cmake --fresh/);
});

test('dependency fingerprints survive worktree relocation and reject recipe/toolchain changes', t => {
    const { root } = fixture(t);
    const first = join(root, 'first');
    const second = join(root, 'second');
    for (const source of [first, second]) {
        mkdirSync(source);
        writeFileSync(join(source, 'recipe.cmake'), 'set(VERSION 1)');
        writeFileSync(join(source, 'unrelated.cpp'), source);
    }
    const digest = (source, compiler = 'gcc12') => fingerprint({
        kind, source, inputs: ['recipe.cmake'], identity: [compiler, `-I${source}/include`],
    });
    assert.equal(digest(first), digest(second));
    assert.notEqual(digest(first), digest(second, 'gcc13'));
    writeFileSync(join(second, 'recipe.cmake'), 'set(VERSION 2)');
    assert.notEqual(digest(first), digest(second));
});

test('native tool identity ignores irrelevant PATH entries but detects a replaced tool', {
    skip: process.platform !== 'linux' || spawnSync('cmake', ['--version']).status !== 0,
}, t => {
    const { root } = fixture(t);
    const empty = join(root, 'empty-bin');
    const override = join(root, 'override-bin');
    mkdirSync(empty);
    mkdirSync(override);
    writeFileSync(join(override, 'ar'), '#!/bin/sh\nexit 1\n', { mode: 0o755 });
    const probe = join(root, 'tools.cmake');
    const module = fileURLToPath(new URL('../cmake/NovelTeaLocalToolIdentity.cmake', import.meta.url));
    writeFileSync(probe, `cmake_minimum_required(VERSION 3.24)\ninclude("${module}")\nnoveltea_local_tool_identity(identity)\nmessage("\${identity}")\n`);
    const identity = path => {
        const result = spawnSync('cmake', ['-P', probe], { encoding: 'utf8',
            env: { ...process.env, PATH: path } });
        assert.equal(result.status, 0, result.stderr);
        return result.stderr;
    };
    const original = process.env.PATH;
    const before = identity(original);
    assert.equal(identity(`${empty}:${original}:${empty}`), before);
    assert.notEqual(identity(`${override}:${original}`), before);
});

test('vcpkg recipe variants with identical installed bytes reuse one immutable prefix', t => {
    const { root, cache, build } = fixture(t);
    const source = join(root, 'worktree');
    const installer = join(root, 'vcpkg');
    writeFileSync(installer, `#!/bin/sh
for arg in "$@"; do
    case "$arg" in --x-install-root=*) prefix="\${arg#*=}";; esac
done
mkdir -p "$prefix/vcpkg" "$prefix/include"
printf '%s' installed > "$prefix/vcpkg/status"
printf '%s' "$FIXTURE_HEADER" > "$prefix/include/probe.h"
printf '{"manifest-path":"/fixture/%s/vcpkg.json"}\n' "$FIXTURE_RECIPE" > "$prefix/vcpkg/manifest-info.json"
`, { mode: 0o755 });
    const resolve = (identity, header, consumer = build, resolver = script) => {
        const result = spawnSync(process.execPath, [resolver, 'resolve', '--root', cache,
            '--source', source, '--build', consumer, '--kind', 'vcpkg', '--vcpkg', installer,
            '--identity=' + identity], { encoding: 'utf8', env: { ...process.env,
                FIXTURE_HEADER: header, FIXTURE_RECIPE: identity } });
        assert.equal(result.status, 0, result.stderr);
        return result.stdout.trim();
    };
    const first = resolve('toolchain-a', 'one');
    const secondBuild = join(source, 'second-build');
    mkdirSync(secondBuild);
    assert.equal(resolve('toolchain-b', 'one', secondBuild), first);
    assert.equal(resolve('toolchain-b', 'unused', secondBuild), first, 'warm alias must not reinstall');
    assert.notEqual(resolve('toolchain-c', 'two', secondBuild), first);
    // Cache-maintenance edits must not invalidate unrelated producer recipes.
    const alternate = join(root, 'alternate-cache.mjs');
    const original = readFileSync(script, 'utf8');
    writeFileSync(alternate, original + '\n// Unrelated maintenance change.\n');
    assert.equal(resolve('toolchain-b', 'unused', secondBuild, alternate), first);
    writeFileSync(alternate, original.replace(
        "throw new Error('vcpkg did not produce an installation database');",
        "throw new Error('vcpkg did not produce an installation database');\n" +
        "    writeFileSync(join(path, 'vcpkg_installed', 'producer-marker'), 'changed');"));
    const changed = resolve('toolchain-b', 'one', secondBuild, alternate);
    assert.notEqual(changed, first);
    assert.ok(existsSync(join(changed, 'vcpkg_installed', 'producer-marker')));
    const key = first.split('/').at(-1);
    assert.equal(liveReferences(cache, 'vcpkg', key).length, 2);
    validatePackage(first, 'vcpkg', key, true);
    const clear = () => spawnSync(process.execPath, [script, 'clear', '--root', cache], { encoding: 'utf8' });
    assert.equal(clear().status, 0);
    assert.ok(existsSync(first), 'alias consumers protect the canonical prefix');
    rmSync(build, { recursive: true });
    rmSync(secondBuild, { recursive: true });
    assert.equal(clear().status, 0);
    assert.ok(!existsSync(first));
    mkdirSync(secondBuild);
    const recovered = resolve('toolchain-b', 'one', secondBuild);
    assert.equal(readFileSync(join(recovered, 'vcpkg_installed', 'include', 'probe.h'), 'utf8'), 'one');
});

test('editor shaders require opt-in, use a separate cache, and never enter runtime staging', {
    skip: process.platform !== 'linux' || spawnSync('cmake', ['--version']).status !== 0,
}, t => {
    const { root, cache, build } = fixture(t);
    const source = fileURLToPath(new URL('../', import.meta.url));
    const compiler = join(root, 'shaderc');
    const includes = join(root, 'include');
    mkdirSync(includes);
    writeFileSync(join(includes, 'bgfx_shader.sh'), '');
    // A deterministic compiler stand-in exercises the real CMake recipes
    // and cache publication. Native/Web builds separately compile real shaders.
    writeFileSync(compiler, '#!/bin/sh\nwhile [ "$#" -gt 0 ]; do\n  if [ "$1" = "-o" ]; then printf shader > "$2"; exit 0; fi\n  shift\ndone\nexit 1\n', { mode: 0o755 });
    const materialize = (kind, enabled, output) => spawnSync(process.execPath, [
        script, 'materialize-shaders', '--kind=' + kind, '--root=' + cache,
        '--source=' + source, '--build=' + build, '--output=' + output,
        '--option=-DNOVELTEA_CLI_EXECUTABLE=' + compiler,
        '--option=-DNOVELTEA_BGFX_SHADER_INCLUDE_DIR=' + includes,
        '--option=-DNOVELTEA_SHADER_VARIANTS=glsl-330',
        '--option=-DNOVELTEA_ENABLE_EDITOR_VIEWPORT=' + enabled,
    ], { encoding: 'utf8' });
    const runtime = join(root, 'runtime');
    const editor = join(root, 'editor');
    const relativeShader = 'shaders/bgfx/glsl-330/editor_world_solid.fs.bin';
    assert.notEqual(materialize('editor-shaders', 'OFF', editor).status, 0);
    const positive = materialize('editor-shaders', 'ON', editor);
    assert.equal(positive.status, 0, positive.stderr);
    assert.ok(existsSync(join(editor, relativeShader)));
    assert.ok(!existsSync(join(editor, 'shaders/bgfx/glsl-330/quad.fs.bin')));
    const ordinary = materialize('shaders', 'OFF', runtime);
    assert.equal(ordinary.status, 0, ordinary.stderr);
    assert.ok(existsSync(join(runtime, 'shaders/bgfx/glsl-330/quad.fs.bin')));
    assert.ok(!existsSync(join(runtime, relativeShader)));
    assert.ok(existsSync(join(cache, 'dependencies', 'editor-shaders')));
    assert.ok(existsSync(join(cache, 'dependencies', 'shaders')));
    writeFileSync(join(runtime, relativeShader), 'stale');
    const stage = join(root, 'stage');
    const staged = spawnSync('cmake', [
        '-DNOVELTEA_SHADER_SET=runtime', '-DNOVELTEA_SHADER_VARIANTS=glsl-330',
        '-DNOVELTEA_SHADER_ASSET_SOURCE=' + runtime,
        '-DNOVELTEA_SHADER_ASSET_DESTINATION=' + stage,
        '-P', join(source, 'cmake', 'StageNovelTeaShaders.cmake'),
    ], { encoding: 'utf8' });
    assert.equal(staged.status, 0, staged.stderr);
    assert.ok(existsSync(join(stage, 'shaders/bgfx/glsl-330/quad.fs.bin')));
    assert.ok(!existsSync(join(stage, relativeShader)));
    const warm = materialize('shaders', 'OFF', runtime);
    assert.equal(warm.status, 0, warm.stderr);
    assert.ok(!existsSync(join(runtime, relativeShader)));
});

test('publication is complete, reused, protected by references, and checked for corruption', t => {
    const { root, cache, build } = fixture(t);
    const secondBuild = join(root, 'second', 'build');
    mkdirSync(secondBuild, { recursive: true });
    const path = publishPackage(cache, kind, key, build,
        path => writeFileSync(join(path, 'library.a'), 'archive'));
    assert.equal(publishPackage(cache, kind, key, secondBuild,
        () => assert.fail('cache hit must not rebuild')), path);
    assert.equal(liveReferences(cache, kind, key).length, 2);
    validatePackage(path, kind, key, true);
    const clear = () => spawnSync(process.execPath, [script, 'clear', '--root', cache], { encoding: 'utf8' });
    assert.equal(clear().status, 0);
    assert.ok(existsSync(path));
    writeFileSync(join(path, 'library.a'), 'corrupt');
    assert.throws(() => validatePackage(path, kind, key, true), /Changed package file/);
    assert.throws(() => publishPackage(cache, kind, key, build,
        () => assert.fail('must not replace live corrupted package')), /Changed package file/);
    rmSync(build, { recursive: true });
    assert.equal(clear().status, 0);
    assert.ok(existsSync(path));
    rmSync(secondBuild, { recursive: true });
    assert.equal(clear().status, 0);
    assert.ok(!existsSync(path));
});

test('interrupted producer leaves no published manifest and can be retried', t => {
    const { cache, build } = fixture(t);
    const path = join(cache, 'dependencies', kind, key);
    mkdirSync(path, { recursive: true });
    writeFileSync(join(path, 'partial'), 'previous interruption');
    assert.throws(() => publishPackage(cache, kind, key, build, p => {
        assert.ok(!existsSync(join(p, 'partial')));
        writeFileSync(join(p, 'partial'), 'interrupted');
        throw new Error('producer failed');
    }), /producer failed/);
    assert.ok(!existsSync(join(path, 'manifest.json')));
    publishPackage(cache, kind, key, build, p => writeFileSync(join(p, 'library.a'), 'archive'));
    validatePackage(path, kind, key, true);
});

test('concurrent consumers serialize one producer and all retain references', async t => {
    const { root, cache } = fixture(t);
    const locks = join(cache, 'locks');
    mkdirSync(locks, { recursive: true });
    const marker = join(root, 'producer-count');
    const module = new URL('./build-cache.mjs', import.meta.url).href;
    const code = `
        import { publishPackage } from ${JSON.stringify(module)};
        import { appendFileSync, writeFileSync } from 'node:fs';
        import { join } from 'node:path';
        const [cache, build, marker] = process.argv.slice(1);
        publishPackage(cache, ${JSON.stringify(kind)}, ${JSON.stringify(key)}, build, path => {
            appendFileSync(marker, '1');
            writeFileSync(join(path, 'library.a'), 'archive');
        });
    `;
    const children = Array.from({ length: 4 }, (_, i) => {
        const build = join(root, `worktree-${i}`, 'build');
        mkdirSync(build, { recursive: true });
        return new Promise((resolve, reject) => {
            const child = spawn('flock', [join(locks, `${kind}-${key}.lock`), process.execPath,
                '--input-type=module', '-e', code, cache, build, marker], { stdio: 'inherit' });
            child.on('error', reject);
            child.on('exit', code => code === 0 ? resolve() : reject(new Error(`child exit ${code}`)));
        });
    });
    await Promise.all(children);
    assert.equal(readFileSync(marker, 'utf8'), '1');
    assert.equal(liveReferences(cache, kind, key).length, 4);
});
