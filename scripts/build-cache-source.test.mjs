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
    const first = resolveSource('source-archive', url, digest, builds[0]);
    assert.deepEqual(readFileSync(join(first, 'source.tar.gz')), bytes);
    rmSync(archive);
    assert.equal(resolveSource('source-archive', url, digest, builds[1]), first);
    resolveSource('source-archive', url, '0'.repeat(64), builds[1], 1);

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
