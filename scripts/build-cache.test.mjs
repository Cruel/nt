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
