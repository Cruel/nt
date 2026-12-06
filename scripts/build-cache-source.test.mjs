import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { spawnSync } from 'node:child_process';
import { existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join } from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';
import test from 'node:test';

const script = fileURLToPath(new URL('./build-cache.mjs', import.meta.url));
const source = dirname(dirname(script));
const toolsAvailable = ['git', 'cmake', 'flock'].every(tool =>
    spawnSync(tool, ['--version'], { stdio: 'ignore' }).status === 0);

test('pinned source archives and Git revisions are acquired once and reused offline', {
    skip: process.platform !== 'linux' || !toolsAvailable,
}, t => {
    const root = mkdtempSync(join(tmpdir(), 'noveltea-cache-source-'));
    t.after(() => rmSync(root, { recursive: true, force: true }));
    const cache = join(root, 'cache');
    const builds = ['a', 'b'].map(name => join(root, name, 'build'));
    for (const build of builds) mkdirSync(build, { recursive: true });
    function run(command, args, cwd = root, expected = 0) {
        const result = spawnSync(command, args, { cwd, encoding: 'utf8' });
        assert.equal(result.status, expected, `${command}: ${result.stderr}\n${result.stdout}`);
        return result.stdout.trim();
    }
    function resolveSource(kind, origin, revision, build, expected = 0) {
        return run(process.execPath, [script, 'resolve', '--root', cache, '--source', source,
            '--build', build, '--kind', kind, '--input=cmake/NovelTeaCachedSources.cmake',
            '--input=cmake/DownloadCachedSource.cmake', `--option=${origin}`, `--option=${revision}`],
            root, expected);
    }

    const archive = join(root, 'upstream.tar.gz');
    const bytes = Buffer.from('pinned archive content');
    const digest = createHash('sha256').update(bytes).digest('hex');
    writeFileSync(archive, bytes);
    const url = pathToFileURL(archive).href;
    const first = resolveSource('source-archive', url, `SHA256=${digest}`, builds[0]);
    assert.deepEqual(readFileSync(join(first, 'source.tar.gz')), bytes);
    rmSync(archive);
    assert.equal(resolveSource('source-archive', url, `SHA256=${digest}`, builds[1]), first);
    resolveSource('source-archive', url, `SHA256=${'0'.repeat(64)}`, builds[1], 1);

    const repo = join(root, 'upstream');
    mkdirSync(repo);
    run('git', ['init', '-q'], repo);
    writeFileSync(join(repo, 'file.txt'), 'pinned revision\n');
    run('git', ['add', 'file.txt'], repo);
    run('git', ['-c', 'user.name=Cache Test', '-c', 'user.email=cache-test@example.invalid',
        'commit', '-qm', 'fixture'], repo);
    const revision = run('git', ['rev-parse', 'HEAD'], repo);
    const gitPackage = resolveSource('source-git', repo, revision, builds[0]);
    rmSync(repo, { recursive: true });
    assert.equal(resolveSource('source-git', repo, revision, builds[1]), gitPackage);
    const checkout = join(root, 'checkout');
    run('git', ['clone', '-q', join(gitPackage, 'repository.git'), checkout]);
    assert.equal(run('git', ['rev-parse', 'HEAD'], checkout), revision);
    assert.equal(readFileSync(join(checkout, 'file.txt'), 'utf8'), 'pinned revision\n');
    run(process.execPath, [script, 'doctor', '--root', cache]);
    run(process.execPath, [script, 'clear', '--root', cache]);
    assert.ok(existsSync(first) && existsSync(gitPackage));
    for (const build of builds) rmSync(build, { recursive: true });
    run(process.execPath, [script, 'clear', '--root', cache]);
    assert.ok(!existsSync(first) && !existsSync(gitPackage));
});

test('FetchContent reuses verified sources across private builds and patch variants', {
    skip: process.platform !== 'linux' || !toolsAvailable,
}, t => {
    const root = mkdtempSync(join(tmpdir(), 'noveltea-fetch-cache-'));
    t.after(() => rmSync(root, { recursive: true, force: true }));
    const cache = join(root, 'cache');
    const upstream = join(root, 'upstream');
    mkdirSync(upstream);
    writeFileSync(join(upstream, 'file.txt'), 'original\n');
    const archive = join(root, 'fixture.tar.gz');
    function run(command, args, cwd = root, extraEnv = {}) {
        const env = { ...process.env };
        delete env.CI;
        delete env.GITHUB_ACTIONS;
        Object.assign(env, extraEnv);
        const result = spawnSync(command, args, { cwd, env, encoding: 'utf8' });
        assert.equal(result.status, 0, `${command}: ${result.stderr}\n${result.stdout}`);
        return result.stdout.trim();
    }
    run('cmake', ['-E', 'tar', 'czf', archive, 'upstream']);
    const digest = createHash('sha512').update(readFileSync(archive)).digest('hex');
    run('git', ['init', '-q'], upstream);
    run('git', ['add', 'file.txt'], upstream);
    run('git', ['-c', 'user.name=Cache Test', '-c', 'user.email=cache-test@example.invalid',
        'commit', '-qm', 'fixture'], upstream);
    const commit = run('git', ['rev-parse', 'HEAD'], upstream);
    function configure(name, patch, flags = [], env = {}, expected = `${patch}\n|${patch}\n`) {
        const project = join(root, name);
        mkdirSync(project, { recursive: true });
        writeFileSync(join(project, 'patch.cmake'), `file(WRITE "file.txt" "${patch}\\n")\n`);
        writeFileSync(join(project, 'CMakeLists.txt'), `cmake_minimum_required(VERSION 3.25)
project(SourceFixture NONE)
include("${source}/cmake/NovelTeaCachedSources.cmake")
noveltea_fetchcontent_declare(archive
    URL "${pathToFileURL(archive).href}"
    URL_HASH SHA512=${digest}
    PATCH_COMMAND "\${CMAKE_COMMAND}" -P "\${CMAKE_CURRENT_SOURCE_DIR}/patch.cmake")
noveltea_fetchcontent_declare(repository
    GIT_REPOSITORY "${upstream}"
    GIT_TAG ${commit}
    PATCH_COMMAND "\${CMAKE_COMMAND}" -P "\${CMAKE_CURRENT_SOURCE_DIR}/patch.cmake")
FetchContent_MakeAvailable(archive repository)
file(READ "\${archive_SOURCE_DIR}/file.txt" archive_contents)
file(READ "\${repository_SOURCE_DIR}/file.txt" git_contents)
file(WRITE "\${CMAKE_BINARY_DIR}/result" "\${archive_contents}|\${git_contents}")
`);
        const build = join(project, 'build');
        run('cmake', ['-S', project, '-B', build, `-DNOVELTEA_BUILD_CACHE_ROOT=${cache}`, ...flags], root, env);
        assert.equal(readFileSync(join(build, 'result'), 'utf8'), expected);
        return build;
    }
    const bypass = join(root, 'bypass-cache');
    configure('disabled', 'direct', [`-DNOVELTEA_BUILD_CACHE_ROOT=${bypass}`, '-DNOVELTEA_LOCAL_SOURCE_CACHE=OFF']);
    configure('ci', 'direct', [`-DNOVELTEA_BUILD_CACHE_ROOT=${bypass}`], { CI: '1' });
    assert.ok(!existsSync(bypass), 'disabled source caching and CI must not publish packages');
    const a = configure('a', 'patch A', ['-DCMAKE_BUILD_TYPE=Release']);
    rmSync(archive);
    rmSync(upstream, { recursive: true });
    const override = join(root, 'override');
    mkdirSync(override);
    writeFileSync(join(override, 'file.txt'), 'user override\n');
    configure('override-build', 'unused', [`-DNOVELTEA_BUILD_CACHE_ROOT=${bypass}`,
        `-DFETCHCONTENT_SOURCE_DIR_ARCHIVE=${override}`, `-DFETCHCONTENT_SOURCE_DIR_REPOSITORY=${override}`],
        {}, 'user override\n|user override\n');
    assert.ok(!existsSync(bypass), 'explicit source overrides must not trigger cache resolution');
    const b = configure('b', 'patch B', ['-DCMAKE_BUILD_TYPE=MinSizeRel']);
    assert.equal(readFileSync(join(a, '_deps', 'archive-src', 'file.txt'), 'utf8'), 'patch A\n');
    assert.equal(readFileSync(join(a, '_deps', 'repository-src', 'file.txt'), 'utf8'), 'patch A\n');
    rmSync(b, { recursive: true });
    configure('b', 'patch B');
    run(process.execPath, [script, 'doctor', '--root', cache]);
});
