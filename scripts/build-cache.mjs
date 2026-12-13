import { createHash } from 'node:crypto';
import {
    closeSync, cpSync, existsSync, lstatSync, mkdirSync, openSync, readdirSync,
    readFileSync, readlinkSync, readSync, realpathSync, renameSync, rmSync, statSync, writeFileSync,
} from 'node:fs';
import { homedir } from 'node:os';
import { dirname, isAbsolute, join, relative, resolve } from 'node:path';
import { spawnSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import { parseArgs } from 'node:util';

const script = fileURLToPath(import.meta.url);
const sourceRoot = dirname(dirname(script));
const format = 'noveltea-local-build-package';
const version = 1;
const sha = value => createHash('sha256').update(value).digest('hex');
const keyPattern = /^[a-f0-9]{64}$/;
const kinds = new Set(['vcpkg', 'bgfx', 'rmlui', 'rmlui-bgfx', 'lief', 'shaders', 'editor-shaders',
    'source-archive', 'source-git']);

function hashFile(path) {
    const hash = createHash('sha256');
    const fd = openSync(path, 'r');
    try {
        const buffer = Buffer.allocUnsafe(1024 * 1024);
        let count;
        while ((count = readSync(fd, buffer, 0, buffer.length, null)) > 0)
            hash.update(buffer.subarray(0, count));
        return hash.digest('hex');
    } finally {
        closeSync(fd);
    }
}

function run(command, args, cwd, env = process.env) {
    const result = spawnSync(command, args, { cwd, env, stdio: ['ignore', 2, 2] });
    if (result.error || result.status !== 0)
        throw new Error(`${command} failed (${result.error ?? result.signal ?? result.status})`);
}

function defaultRoot() {
    return resolve(process.env.NOVELTEA_BUILD_CACHE_ROOT ||
        join(process.env.XDG_CACHE_HOME || join(homedir(), '.cache'), 'noveltea', 'build-cache'));
}

function filesUnder(root, dir = root) {
    const files = [];
    for (const entry of readdirSync(dir, { withFileTypes: true }).sort((a, b) => a.name.localeCompare(b.name))) {
        // Source checkout metadata and disposable producer bookkeeping are not package inputs.
        if (entry.name === '.git') continue;
        const path = join(dir, entry.name);
        if (entry.isDirectory()) files.push(...filesUnder(root, path));
        else if (entry.isFile() || entry.isSymbolicLink()) files.push(relative(root, path));
        else throw new Error(`Unsupported cache file: ${path}`);
    }
    return files;
}

function inventory(root) {
    return filesUnder(root).filter(path => path !== 'manifest.json' && path !== 'manifest.tmp')
        .map(path => {
            const full = join(root, path);
            const stat = lstatSync(full);
            if (stat.isSymbolicLink()) {
                const target = readlinkSync(full);
                // Do not publish links that escape the immutable package.
                const resolved = relative(root, resolve(dirname(full), target));
                if (isAbsolute(target) || resolved === '..' || resolved.startsWith('../'))
                    throw new Error(`Escaping package symlink: ${path}`);
                return { path, link: target };
            }
            return { path, bytes: stat.size, mtime: stat.mtimeMs, sha256: hashFile(full) };
        });
}

export function fingerprint({ kind, source, inputs, identity }) {
    if (!kinds.has(kind)) throw new Error(`Unknown package kind: ${kind}`);
    const root = realpathSync(source);
    const records = inputs.flatMap(input => {
        const full = resolve(root, input);
        const name = relative(root, full);
        if (name === '..' || name.startsWith('../') || isAbsolute(name))
            throw new Error(`Recipe input must be inside the source tree: ${input}`);
        if (statSync(full).isDirectory())
            return filesUnder(full).map(path => [join(name, path), hashFile(join(full, path))]);
        return [[name, hashFile(full)]];
    }).sort((a, b) => a[0].localeCompare(b[0]));
    const normalized = identity.map(value => value.replaceAll(root, '<source>'));
    return sha(JSON.stringify({ format, version, kind, inputs: records, identity: normalized }));
}

function packagePath(root, kind, key) {
    if (!kinds.has(kind) || !keyPattern.test(key)) throw new Error('Invalid package identity');
    return join(root, 'dependencies', kind, key);
}

function lockPath(root, kind, key) {
    const dir = join(root, 'locks');
    mkdirSync(dir, { recursive: true });
    return join(dir, `${kind}-${key}.lock`);
}

function refDir(root, kind, key) {
    return join(root, 'references', kind, key);
}

export function registerReference(root, kind, key, build) {
    const path = resolve(build);
    if (!statSync(path).isDirectory()) throw new Error(`Build reference does not exist: ${path}`);
    const dir = refDir(root, kind, key);
    mkdirSync(dir, { recursive: true });
    const name = join(dir, sha(path));
    writeFileSync(`${name}.tmp`, JSON.stringify({ build: path }));
    renameSync(`${name}.tmp`, name);
}

export function liveReferences(root, kind, key) {
    const dir = refDir(root, kind, key);
    if (!existsSync(dir)) return [];
    return readdirSync(dir).filter(name => keyPattern.test(name)).flatMap(name => {
        try {
            const { build } = JSON.parse(readFileSync(join(dir, name), 'utf8'));
            if (!isAbsolute(build)) throw new Error('Invalid build path');
            return existsSync(build) ? [build] : [];
        } catch {
            // An unreadable reference must never make a package eligible for deletion.
            return [`unreadable reference: ${join(dir, name)}`];
        }
    });
}

export function validatePackage(path, kind, key, full = false) {
    if (!lstatSync(path).isDirectory()) throw new Error(`Invalid package directory: ${path}`);
    const manifest = JSON.parse(readFileSync(join(path, 'manifest.json'), 'utf8'));
    if (manifest.format !== format || manifest.version !== version || manifest.kind !== kind ||
        manifest.key !== key || !Array.isArray(manifest.files) || !manifest.files.length)
        throw new Error(`Invalid package manifest: ${path}`);
    const seen = new Set();
    for (const entry of manifest.files) {
        if (typeof entry.path !== 'string' || isAbsolute(entry.path) ||
            entry.path.split('/').some(part => part === '..' || part === '.'))
            throw new Error(`Invalid package member: ${entry.path}`);
        if (seen.has(entry.path)) throw new Error(`Duplicate package member: ${entry.path}`);
        seen.add(entry.path);
        const file = join(path, entry.path);
        const stat = lstatSync(file);
        if ('link' in entry) {
            if (!stat.isSymbolicLink() || readlinkSync(file) !== entry.link)
                throw new Error(`Changed package symlink: ${file}`);
        } else if (!stat.isFile() || stat.size !== entry.bytes ||
            ((full || stat.mtimeMs !== entry.mtime) && hashFile(file) !== entry.sha256)) {
            throw new Error(`Changed package file: ${file}`);
        }
    }
    if (full && filesUnder(path).some(file => file !== 'manifest.json' && !seen.has(file)))
        throw new Error(`Unexpected package files: ${path}`);
    return manifest;
}

// The caller holds the package lock from before validation until reference
// registration. A stable final path is necessary for DW_AT_comp_dir and CMake
// exports; manifest rename is the publication boundary, not a directory rename.
export function publishPackage(root, kind, key, build, produce) {
    const path = packagePath(root, kind, key);
    if (existsSync(join(path, 'manifest.json'))) {
        validatePackage(path, kind, key);
    } else {
        if (liveReferences(root, kind, key).length)
            throw new Error(`Incomplete package still has live references: ${path}`);
        rmSync(path, { recursive: true, force: true });
        mkdirSync(path, { recursive: true });
        try {
            produce(path);
            const files = inventory(path);
            if (!files.length) throw new Error('Cannot publish an empty package');
            const manifest = { format, version, kind, key, files,
                bytes: files.reduce((sum, file) => sum + (file.bytes || 0), 0) };
            writeFileSync(join(path, 'manifest.tmp'), JSON.stringify(manifest));
            renameSync(join(path, 'manifest.tmp'), join(path, 'manifest.json'));
        } catch (error) {
            rmSync(path, { recursive: true, force: true });
            throw error;
        }
    }
    registerReference(root, kind, key, build);
    return path;
}

function listPackages(root) {
    const result = [];
    for (const kind of kinds) {
        const dir = join(root, 'dependencies', kind);
        if (!existsSync(dir)) continue;
        for (const entry of readdirSync(dir, { withFileTypes: true })) {
            if (!entry.isDirectory() || !keyPattern.test(entry.name)) continue;
            const key = entry.name;
            const path = packagePath(root, kind, key);
            const refs = liveReferences(root, kind, key);
            let bytes = 0;
            let lastUsed = 0;
            const manifest = join(path, 'manifest.json');
            if (existsSync(manifest)) {
                try { bytes = JSON.parse(readFileSync(manifest, 'utf8')).bytes; }
                catch { /* doctor reports invalid manifests */ }
                lastUsed = statSync(manifest).mtimeMs;
            }
            const references = refDir(root, kind, key);
            if (existsSync(references)) {
                for (const name of readdirSync(references))
                    lastUsed = Math.max(lastUsed, statSync(join(references, name)).mtimeMs);
            }
            result.push({ kind, key, path, bytes, lastUsed, refs, complete: existsSync(manifest) });
        }
    }
    return result.sort((a, b) => a.lastUsed - b.lastUsed);
}

function removePackage(root, kind, key, dryRun) {
    if (liveReferences(root, kind, key).length) return false;
    const path = packagePath(root, kind, key);
    if (existsSync(path)) {
        console.log(`${dryRun ? 'Would remove' : 'Removing'} ${kind}/${key}`);
        if (!dryRun) {
            rmSync(path, { recursive: true, force: true });
            rmSync(refDir(root, kind, key), { recursive: true, force: true });
        }
    }
    return true;
}

function runLocked(root, kind, key, args, nonblocking = false) {
    const result = spawnSync('flock', [...(nonblocking ? ['-n'] : []), lockPath(root, kind, key),
        process.execPath, script, ...args], { stdio: 'inherit' });
    if (result.error) throw result.error;
    return result.status ?? 1;
}

// Only vcpkg installations are eligible: other packages retain their producer
// paths in CMake exports and debug data. Compare every installed member, except
// vcpkg's known producer-manifest location (shared prefixes never install).
function vcpkgContentIdentity(path, manifest) {
    const entries = manifest.files.map(file => {
        if (file.path === 'vcpkg_installed/vcpkg/manifest-info.json' && file.sha256) {
            const info = JSON.parse(readFileSync(join(path, file.path), 'utf8'));
            if (Object.keys(info).length === 1 && typeof info['manifest-path'] === 'string' &&
                isAbsolute(info['manifest-path']) && info['manifest-path'].endsWith('/vcpkg.json'))
                return [file.path, 'producer-manifest-location'];
        }
        return [file.path, file.bytes ?? null, file.sha256 ?? null, file.link ?? null];
    });
    return sha(JSON.stringify(entries.sort((a, b) => a[0].localeCompare(b[0]))));
}

function vcpkgAliasPath(root, key) {
    return join(root, 'aliases', 'vcpkg', key);
}

function reuseVcpkg(root, key, build, digest, nonblocking = false) {
    return runLocked(root, 'vcpkg', key, ['_reuse-vcpkg', '--root', root, '--key', key,
        '--build', build, '--identity', digest, ...(nonblocking ? ['--full'] : [])], nonblocking) === 0;
}

// Called with the recipe lock held. A canonical prefix is protected by its own
// lock until the consumer reference is registered. Never relocate a published
// installation or change a recipe's path after an existing build used it.
function resolveVcpkg(root, key, build, produce) {
    const alias = vcpkgAliasPath(root, key);
    if (existsSync(alias)) {
        const [canonical, digest, ...rest] = readFileSync(alias, 'utf8').trim().split(' ');
        if (!keyPattern.test(canonical) || !keyPattern.test(digest) || canonical === key || rest.length)
            throw new Error(`Invalid vcpkg recipe alias: ${alias}`);
        if (reuseVcpkg(root, canonical, build, digest)) return;
        // A pruned target is disposable; rebuild the original recipe.
        rmSync(alias);
    }
    const path = packagePath(root, 'vcpkg', key);
    const canCanonicalize = !liveReferences(root, 'vcpkg', key).length;
    publishPackage(root, 'vcpkg', key, build, produce);
    if (canCanonicalize) {
        const digest = vcpkgContentIdentity(path, validatePackage(path, 'vcpkg', key));
        const candidates = readdirSync(dirname(path), { withFileTypes: true })
            .filter(entry => entry.isDirectory() && keyPattern.test(entry.name) && entry.name !== key)
            .flatMap(entry => {
                const manifestPath = join(dirname(path), entry.name, 'manifest.json');
                if (existsSync(vcpkgAliasPath(root, entry.name))) return [];
                try {
                    const manifest = JSON.parse(readFileSync(manifestPath, 'utf8'));
                    if (manifest.format !== format || manifest.version !== version ||
                        manifest.kind !== 'vcpkg' || manifest.key !== entry.name ||
                        vcpkgContentIdentity(dirname(manifestPath), manifest) !== digest) return [];
                    return [{ key: entry.name, created: statSync(manifestPath).mtimeMs }];
                } catch { return []; }
            }).sort((a, b) => a.created - b.created || a.key.localeCompare(b.key));
        for (const candidate of candidates) {
            // Nonblocking avoids nested-lock deadlocks with another producer.
            if (!reuseVcpkg(root, candidate.key, build, digest, true)) continue;
            mkdirSync(dirname(alias), { recursive: true });
            writeFileSync(`${alias}.tmp`, `${candidate.key} ${digest}\n`);
            renameSync(`${alias}.tmp`, alias);
            rmSync(join(refDir(root, 'vcpkg', key), sha(resolve(build))), { force: true });
            if (!liveReferences(root, 'vcpkg', key).length) {
                rmSync(path, { recursive: true, force: true });
                rmSync(refDir(root, 'vcpkg', key), { recursive: true, force: true });
            }
            return;
        }
    }
    console.log(path);
}

function produceSourceArchive(path, source, options) {
    const args = options.option || [];
    const [url, digest] = args;
    if (args.length !== 2 || !/^(SHA256=[a-f0-9]{64}|SHA512=[a-f0-9]{128})$/.test(digest))
        throw new Error('A source archive requires an origin and SHA-256 or SHA-512 checksum');
    run(options.cmake || 'cmake', [`-DSOURCE_URL=${url}`, `-DSOURCE_HASH=${digest}`,
        `-DSOURCE_DESTINATION=${join(path, 'source.tar.gz')}`,
        '-P', join(source, 'cmake', 'DownloadCachedSource.cmake')], source);
}

function produceSourceGit(path, source, options) {
    const args = options.option || [];
    const [url, revision] = args;
    if (args.length !== 2 || !/^[a-f0-9]{40}$/.test(revision))
        throw new Error('A Git source requires an origin and full pinned commit');
    const repo = join(path, 'repository.git');
    run('git', ['init', '--bare', '--quiet', repo], source);
    run('git', ['-C', repo, 'fetch', '--no-tags', '--depth=1', '--', url, revision], source);
    run('git', ['-C', repo, 'update-ref', 'refs/heads/pinned', revision], source);
    run('git', ['-C', repo, 'symbolic-ref', 'HEAD', 'refs/heads/pinned'], source);
}

function produceVcpkg(path, source, options) {
    const vcpkg = options.vcpkg;
    if (!vcpkg) throw new Error('vcpkg executable is required');
    // vcpkg owns mutable buildtrees/packages outside the immutable install
    // prefix. Serialize those installs even when package keys differ.
    run('flock', [join(options.root, 'locks', 'vcpkg-install.lock'), vcpkg, 'install',
        `--x-manifest-root=${source}`, `--x-install-root=${join(path, 'vcpkg_installed')}`,
        ...(options.option || [])], source);
    if (!existsSync(join(path, 'vcpkg_installed', 'vcpkg', 'status')))
        throw new Error('vcpkg did not produce an installation database');
}

function produceShaders(path, source, options) {
    const args = options.option || [];
    const editor = options.kind === 'editor-shaders';
    if (editor && !args.some(arg => /^-DNOVELTEA_ENABLE_EDITOR_VIEWPORT=(ON|TRUE|1)$/.test(arg)))
        throw new Error('Editor shader cache requires editor viewport opt-in');
    run(options.cmake || 'cmake', [...args, `-DNOVELTEA_SHADER_OUTPUT_ROOT=${join(path, 'assets')}`,
        `-DNOVELTEA_SHADER_SET=${editor ? 'editor' : 'runtime'}`,
        '-P', join(source, 'cmake', 'CompileNovelTeaShaders.cmake')], source);
    if (!existsSync(join(path, 'assets', 'shaders')))
        throw new Error('Shader compilation did not produce assets');
}

function produceCompiledPackage(path, source, options) {
    const build = join(path, 'build');
    const cmake = options.cmake || 'cmake';
    const env = { ...process.env, CMAKE_BUILD_PARALLEL_LEVEL: process.env.CMAKE_BUILD_PARALLEL_LEVEL || '6' };
    run(cmake, ['-S', source, '-B', build, '-G', 'Ninja',
        `-DNOVELTEA_LOCAL_CACHE_PRODUCER=${options.kind}`, '-DNOVELTEA_LOCAL_THIN_ARCHIVES=OFF',
        `-DNOVELTEA_BUILD_CACHE_ROOT=${options.root}`,
        '-DCMAKE_EXPORT_COMPILE_COMMANDS=ON', ...(options.option || [])], source, env);
    run(cmake, ['--build', build, '--target', 'noveltea-cache-package'], source, env);
    if (!existsSync(join(build, 'noveltea-cache-targets.cmake')))
        throw new Error('Producer did not export CMake targets');
    // The archive members must be self-contained. Preserve .dwo files and
    // sources at their original paths for debugger lookup.
    const exported = readFileSync(join(build, 'noveltea-cache-targets.cmake'), 'utf8');
    const exportsObjects = exported.includes('IMPORTED_OBJECTS');
    for (const file of filesUnder(build)) {
        if (file.endsWith('.a')) {
            const fd = openSync(join(build, file), 'r');
            const bytes = Buffer.alloc(8);
            try { readSync(fd, bytes, 0, bytes.length, 0); } finally { closeSync(fd); }
            const header = bytes.toString();
            if (header !== '!<arch>\n') throw new Error(`Non-self-contained archive: ${file}`);
        }
        if (!exportsObjects && file.endsWith('.o'))
            rmSync(join(build, file));
    }
    // This is a package, not a reusable mutable CMake build. Keep the
    // export, headers, audited commands and split debug data, but retire
    // the generated top-level build graph.
    rmSync(join(build, 'build.ninja'), { force: true });
}

function packageProducer(kind) {
    switch (kind) {
        case 'source-archive': return produceSourceArchive;
        case 'source-git': return produceSourceGit;
        case 'vcpkg': return produceVcpkg;
        case 'shaders': case 'editor-shaders': return produceShaders;
        default: return produceCompiledPackage;
    }
}

function producerIdentity(kind) {
    const producer = packageProducer(kind);
    // Maintenance, locking and other producers do not affect the installed
    // bytes. Hash the selected producer and its shared production helpers.
    const functions = [producer, run];
    if (producer === produceCompiledPackage) functions.push(filesUnder);
    return sha(JSON.stringify(functions.map(fn => fn.toString())));
}

function resolutionKey(opts, source) {
    const external = (opts['external-input'] || []).map(path => {
        const full = realpathSync(path);
        const digest = statSync(full).isDirectory()
            ? sha(JSON.stringify(filesUnder(full).map(file => [file, hashFile(join(full, file))])))
            : hashFile(full);
        return `external=${digest}`;
    });
    return fingerprint({ kind: opts.kind, source, inputs: opts.input || [],
        identity: [...(opts.identity || []), ...(opts.option || []), ...external, producerIdentity(opts.kind)] });
}

function main() {
    const [command = 'status', ...argv] = process.argv.slice(2);
    const { values: opts } = parseArgs({ args: argv, options: {
        root: { type: 'string' }, source: { type: 'string' }, build: { type: 'string' },
        kind: { type: 'string' }, key: { type: 'string' }, input: { type: 'string', multiple: true },
        identity: { type: 'string', multiple: true }, option: { type: 'string', multiple: true },
        vcpkg: { type: 'string' }, cmake: { type: 'string' }, preset: { type: 'string' },
        'external-input': { type: 'string', multiple: true }, output: { type: 'string' },
        'dry-run': { type: 'boolean' }, 'full': { type: 'boolean' }, 'max-bytes': { type: 'string' },
    } });
    opts.root = resolve(opts.root || defaultRoot());
    const source = realpathSync(opts.source || sourceRoot);
    if (command === 'resolve' || command === 'materialize-shaders') {
        const key = resolutionKey(opts, source);
        const code = runLocked(opts.root, opts.kind, key, ['_publish', ...argv, '--key', key]);
        if (code !== 0) process.exitCode = code;
        else if (command === 'materialize-shaders') {
            if (!['shaders', 'editor-shaders'].includes(opts.kind) || !opts.output)
                throw new Error('Shader output directory is required');
            const destination = join(opts.output, 'shaders');
            rmSync(destination, { recursive: true, force: true });
            cpSync(join(packagePath(opts.root, opts.kind, key), 'assets', 'shaders'), destination, { recursive: true });
        }
    } else if (command === '_publish') {
        const checkInputs = () => {
            if (resolutionKey(opts, source) !== opts.key)
                throw new Error('Package inputs changed while waiting for or building the package; configure again');
        };
        checkInputs();
        const produce = path => {
            packageProducer(opts.kind)(path, source, opts);
            checkInputs();
        };
        if (opts.kind === 'vcpkg') resolveVcpkg(opts.root, opts.key, opts.build, produce);
        else console.log(publishPackage(opts.root, opts.kind, opts.key, opts.build, produce));
    } else if (command === '_reuse-vcpkg') {
        const path = packagePath(opts.root, 'vcpkg', opts.key);
        if (!existsSync(join(path, 'manifest.json'))) process.exitCode = 1;
        else {
            const manifest = validatePackage(path, 'vcpkg', opts.key, opts.full);
            if (vcpkgContentIdentity(path, manifest) !== opts.identity?.[0])
                throw new Error(`Vcpkg alias content changed: ${path}`);
            registerReference(opts.root, 'vcpkg', opts.key, opts.build);
            console.log(path);
        }
    } else if (command === '_remove') {
        if (!removePackage(opts.root, opts.kind, opts.key, opts['dry-run'])) process.exitCode = 1;
    } else if (command === 'prepare') {
        run(opts.cmake || 'cmake', ['--preset', opts.preset || 'linux-debug', '-DNOVELTEA_LOCAL_DEPENDENCY_CACHE=ON',
            `-DNOVELTEA_BUILD_CACHE_ROOT=${opts.root}`], source,
            { ...process.env, NOVELTEA_BUILD_CACHE_ROOT: opts.root });
    } else if (['status', 'doctor', 'prune', 'clear'].includes(command)) {
        const packages = listPackages(opts.root);
        const total = packages.reduce((sum, entry) => sum + entry.bytes, 0);
        if (command === 'status') {
            console.log(`Cache: ${opts.root}\n${packages.length} packages, ${(total / 2 ** 30).toFixed(2)} GiB`);
            for (const p of packages)
                console.log(`${p.kind}/${p.key.slice(0, 12)}  ${(p.bytes / 2 ** 20).toFixed(1)} MiB  ${p.refs.length} references${p.complete ? '' : ' (incomplete)'}`);
        } else if (command === 'doctor') {
            for (const p of packages) {
                try { validatePackage(p.path, p.kind, p.key, true); console.log(`OK ${p.path}`); }
                catch (error) { console.error(error.message); process.exitCode = 1; }
            }
        } else {
            const budget = Number(opts['max-bytes'] ?? process.env.NOVELTEA_BUILD_CACHE_MAX_BYTES ?? 20 * 2 ** 30);
            if (!Number.isSafeInteger(budget) || budget < 0) throw new Error('Invalid cache budget');
            let remaining = total;
            for (const p of packages) {
                if (command === 'prune' && remaining <= budget && p.complete) continue;
                if (p.refs.length) continue;
                const code = runLocked(opts.root, p.kind, p.key, ['_remove', '--root', opts.root,
                    '--kind', p.kind, '--key', p.key, ...(opts['dry-run'] ? ['--dry-run'] : [])], true);
                if (code === 0) remaining -= p.bytes;
            }
            if (command === 'prune' && remaining > budget)
                console.error('Cache remains above budget; referenced or locked packages were retained.');
        }
    } else throw new Error(`Unknown command: ${command}`);
}

if (process.argv[1] && resolve(process.argv[1]) === script) {
    try { main(); }
    catch (error) { console.error(`build:cache: ${error.message}`); process.exitCode = 1; }
}
