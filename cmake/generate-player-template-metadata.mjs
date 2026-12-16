#!/usr/bin/env node

import { execFileSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { existsSync, mkdirSync, readFileSync, readdirSync, rmSync, statSync, writeFileSync } from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const installed = path.resolve(process.argv[2]);
const output = path.resolve(process.argv[3]);
const version = process.argv[4];
const buildRoot = process.argv[5] ? path.resolve(process.argv[5]) : path.dirname(installed);
const android = process.argv[6] === '--android';
const cacheFile = path.join(buildRoot, 'CMakeCache.txt');
const cacheContents = existsSync(cacheFile) ? readFileSync(cacheFile, 'utf8') : '';
const devtools = /^NOVELTEA_ENABLE_DEVTOOLS:BOOL=ON$/m.test(cacheContents);
const ozz = /^NOVELTEA_ENABLE_OZZ_ANIMATION:BOOL=ON$/m.test(cacheContents);
const web = /^CMAKE_TOOLCHAIN_FILE:[^=]*=.*emscripten/im.test(cacheContents);
const systemName = /^CMAKE_SYSTEM_NAME:[^=]*=(.+)$/m.exec(cacheContents)?.[1]?.trim();
const linux = !android && !web && (systemName ? systemName === 'Linux' : process.platform === 'linux');
if (!process.argv[2] || !process.argv[3] || !version)
  throw new Error('Usage: generate-player-template-metadata.mjs <vcpkg_installed> <stage> <version> [build-root]');

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const exceptions = JSON.parse(readFileSync(path.join(root, 'cmake/player-license-sources.json'), 'utf8'));
const hash = (data) => createHash('sha256').update(data).digest('hex');
const slug = (value) => value.toLowerCase().replace(/[^a-z0-9]+/g, '-').replace(/^-|-$/g, '');
const licenseName = /^(?:licen[cs]e|copying|copyright|notice)(?:[._-].*)?$/i;
const textDecoder = new TextDecoder('utf-8', { fatal: true });
const notices = [];
const components = [];
const identifiers = new Set();
const shaFile = (file) => hash(readFileSync(file));
rmSync(path.join(output, 'licenses'), { recursive: true, force: true });

function addComponent(name, componentVersion, sources, provenance) {
  if (!name || !componentVersion || !sources.length)
    throw new Error(`Incomplete required license coverage: ${name} ${componentVersion} (${provenance}).`);
  const id = slug(name);
  if (identifiers.has(id)) throw new Error(`Ambiguous duplicate player dependency '${name}'.`);
  identifiers.add(id);
  const licenseFiles = [];
  const sourceNames = new Set();
  for (const source of sources) {
    const absolute = path.resolve(source);
    if (!existsSync(absolute) || !statSync(absolute).isFile())
      throw new Error(`Required ${name} license source missing: ${absolute}`);
    const data = readFileSync(absolute);
    const rendered = textDecoder.decode(data);
    if (!rendered.trim() || data.length > 1024 * 1024 ||
        /[\u0000-\u0008\u000b\u000e-\u001f\u007f-\u009f]/.test(rendered) ||
        /No dependency notice file was found|Resolved dependency license texts are collected|PLACEHOLDER LICENSE/i.test(rendered))
      throw new Error(`Required ${name} license contains empty or placeholder text: ${absolute}`);
    let sourceName = slug(path.basename(source)) || 'notice';
    if (sourceNames.has(sourceName))
      sourceName = slug(`${path.basename(path.dirname(source))}-${path.basename(source)}`);
    if (sourceNames.has(sourceName))
      throw new Error(`Ambiguous license source filenames for ${name}: ${source}`);
    sourceNames.add(sourceName);
    const relative = `licenses/${id}--${sourceName}.txt`;
    if (notices.some((entry) => entry.path === relative))
      throw new Error(`Colliding license destination: ${relative}`);
    mkdirSync(path.dirname(path.join(output, relative)), { recursive: true });
    writeFileSync(path.join(output, relative), data);
    licenseFiles.push({ path: relative, size: data.length, sha256: hash(data) });
  }
  notices.push({ component: name, displayName: exceptions.displayNames[name] ?? name, version: componentVersion, files: licenseFiles });
  components.push({ type: 'library', name, version: componentVersion });
}

function pickSources(source, rules, label) {
  if (rules) return rules.map((relative) => {
    const file = relative.startsWith('@repo/')
      ? path.join(root, relative.slice('@repo/'.length)) : path.join(source, relative);
    if (!existsSync(file) || !statSync(file).isFile())
      throw new Error(`Required ${label} license source missing: ${file}`);
    return file;
  });
  if (!existsSync(source)) throw new Error(`Missing dependency source tree for ${label}: ${source}`);
  const candidates = readdirSync(source).filter((name) => licenseName.test(name) && statSync(path.join(source, name)).isFile()).sort();
  if (candidates.length === 0)
    throw new Error(`Missing applicable license file for ${label} at ${source}; add a targeted source mapping.`);
  return candidates.map((name) => path.join(source, name));
}

function sourceRevision(source) {
  if (!existsSync(path.join(source, '.git')))
    throw new Error(`Source tree has no own Git revision: ${source}; pin its upstream version explicitly.`);
  try { return execFileSync('git', ['-C', source, 'rev-parse', 'HEAD'], { encoding: 'utf8', stdio: ['ignore', 'pipe', 'ignore'] }).trim(); }
  catch {
    throw new Error(`No resolved Git revision for ${source}; record the exact pinned version for this source archive.`);
  }
}

// These pins are declarations about the resolved FetchContent inputs, not free-form
// display strings. Reconcile them with the actual version/tag in CMake's download
// declarations so the SBOM and index cannot agree on the same stale manual pin.
const cmakeDeclarations = [
  path.join(root, 'CMakeLists.txt'),
  path.join(root, 'engine/CMakeLists.txt'),
  ...readdirSync(path.join(root, 'cmake')).filter((name) => name.endsWith('.cmake'))
    .map((name) => path.join(root, 'cmake', name)),
].map((file) => readFileSync(file, 'utf8'));
const pinVariables = Object.fromEntries(cmakeDeclarations.flatMap((cmake) =>
  [...cmake.matchAll(/set\((NOVELTEA_[A-Z0-9_]+)\s+"([^"]+)"\)/g)]
    .map((match) => [match[1], match[2]])));
function expandPin(value, name) {
  return value.replace(/\$\{(NOVELTEA_[A-Z0-9_]+)\}/g, (_, key) => {
    if (!pinVariables[key]) throw new Error(`Unresolved FetchContent pin variable ${key} for ${name}`);
    return pinVariables[key];
  });
}

// The source-cache wrapper resolves to the original URL for private builds
// and to an immutable archive for eligible native builds. Resolve the actual
// declared origin/hash rather than treating its output variable as a URL.
const cachedArchives = Object.fromEntries(cmakeDeclarations.flatMap((cmake) =>
  [...cmake.matchAll(/noveltea_cached_source\(source-archive\s+"([^"]+)"\s+"([^"]+)"\s+(_noveltea_[a-z0-9_]+)\s*\)/g)]
    .map((match) => [match[3], { origin: expandPin(match[1], match[3]), sha256: expandPin(match[2], match[3]) }])));

function fetchedDeclarations(name) {
  return cmakeDeclarations.flatMap((source) =>
    [...source.matchAll(/(?:noveltea_)?FetchContent_Declare\(\s*([\w.]+)([\s\S]*?)\n\s*\)/gi)]
      .filter((match) => match[1].toLowerCase() === name.toLowerCase())
      .map((match) => match[2]),
  );
}

function archiveDeclaration(entry, name) {
  const rawUrl = /\bURL\s+"?([^\s"\)]+)/i.exec(entry)?.[1];
  if (!rawUrl) return null;
  const rawHash = /\bURL_HASH\s+(SHA256|SHA512)=([^\s"\)]+)/i.exec(entry);
  const hash = rawHash ? `${rawHash[1].toUpperCase()}=${expandPin(rawHash[2], name)}` : null;
  const cached = cachedArchives[/^\$\{(_noveltea_[a-z0-9_]+)\}$/.exec(rawUrl)?.[1]];
  if (cached && hash !== `SHA256=${cached.sha256}`)
    throw new Error(`Cached source declaration disagrees with FetchContent hash pin for ${name}`);
  const downloadName = /\bDOWNLOAD_NAME\s+"?([^\s"\)]+)/i.exec(entry)?.[1];
  return { url: cached?.origin ?? expandPin(rawUrl, name), hash, cached: !!cached, downloadName };
}

function verifyFetchedVersion(name, pinned) {
  const declarations = fetchedDeclarations(name);
  if (!declarations.length)
    throw new Error(`No CMake FetchContent declaration for pinned license source '${name}'.`);
  const versionTokens = pinned.split(/[._-]/g).map((part) =>
    part.replace(/[.*+?^${}()|[\]\\]/g, '\\$&'));
  const versionPattern = new RegExp(`(^|[^0-9])${versionTokens.join('[._-]')}(?![0-9])`, 'i');
  if (!declarations.some((entry) => {
    const archive = archiveDeclaration(entry, name);
    const tag = /\bGIT_TAG\s+"?([^\s"\)]+)/i.exec(entry)?.[1];
    // Some releases (notably nv-codec-headers) are fetched by immutable
    // commit archive rather than mutable tag URL. Their explicit pinned
    // version annotation identifies the release; archive identity is still
    // independently verified against the exact declared URL and hash.
    const pinnedComment = /^\s*# Pinned [^\r\n]+/m.exec(entry)?.[0];
    return (archive && versionPattern.test(archive.url)) ||
      (tag && versionPattern.test(expandPin(tag, name))) ||
      (pinnedComment && versionPattern.test(pinnedComment));
  }))
    throw new Error(`Stale license version pin for '${name}': ${pinned} differs from CMake's resolved source declaration.`);
}

// Attest the *resolved* FetchContent inputs, not just matching version words in the
// declarations. An overridden/stale extracted checkout cannot borrow the declared
// version to label unrelated license bytes.
function verifyResolvedFetchedSource(name, source, licenseSources) {
  const prefix = path.join(buildRoot, '_deps', `${name}-subbuild`, `${name}-populate-prefix`, 'src');
  const stamp = path.join(prefix, `${name}-populate-stamp`);
  const urlInfo = path.join(stamp, `${name}-populate-urlinfo.txt`);
  const gitInfo = path.join(stamp, `${name}-populate-gitinfo.txt`);
  // FetchContent retains old method stamps when a dependency changes from URL to Git.
  const infoFile = existsSync(path.join(source, '.git')) ? gitInfo : urlInfo;
  if (!existsSync(infoFile))
    throw new Error(`Missing resolved FetchContent download metadata for ${name}: ${stamp}`);
  const info = readFileSync(infoFile, 'utf8');
  const resolved = /^source_dir=(.+)$/m.exec(info)?.[1]?.trim();
  const configuredBuildRoot = /^CMAKE_CACHEFILE_DIR:INTERNAL=(.+)$/m.exec(cacheContents)?.[1]?.trim();
  const expectedSource = path.join('_deps', `${name}-src`);
  // Container builds can be packaged from their bind-mounted host checkout.
  // Accept only the exact configured build-root relocation, not arbitrary source paths.
  const relocated =
    configuredBuildRoot &&
    path.resolve(source) === path.resolve(buildRoot, expectedSource) &&
    path.resolve(resolved ?? '') === path.resolve(configuredBuildRoot, expectedSource);
  if (!resolved || (path.resolve(resolved) !== path.resolve(source) && !relocated))
    throw new Error(`Resolved FetchContent source path mismatch for ${name}: ${resolved ?? '<unknown>'}`);

  const declaration = fetchedDeclarations(name);
  if (!declaration.length)
    throw new Error(`No FetchContent declaration for resolved source ${name}`);

  const relativeSources = licenseSources.filter((file) =>
    path.resolve(file).startsWith(`${path.resolve(source)}${path.sep}`));
  if (info.includes('method=git')) {
    if (!existsSync(path.join(source, '.git')))
      throw new Error(`Resolved Git source ${name} is not a Git checkout: ${source}`);
    const tags = declaration.map((entry) => /\bGIT_TAG\s+"?([^\s"\)]+)/i.exec(entry)?.[1])
      .filter(Boolean).map((value) => expandPin(value, name));
    if (!tags.length) throw new Error(`No pinned GIT_TAG for ${name}`);
    const rev = (ref) => execFileSync('git', ['-C', source, 'rev-parse', `${ref}^{commit}`],
      { encoding: 'utf8', stdio: ['ignore', 'pipe', 'ignore'] }).trim();
    const head = rev('HEAD');
    if (!tags.some((tag) => {
      try { return rev(tag) === head; } catch { return false; }
    })) throw new Error(`Resolved Git source ${name} is at ${head}, not its FetchContent pin ${tags.join(', ')}`);
    for (const file of relativeSources) {
      const relative = path.relative(source, file).split(path.sep).join('/');
      // Git's clean conversion accounts for core.autocrlf on Windows, while still
      // rejecting content that differs from the pinned blob in the source repository.
      const pristine = execFileSync('git', ['-C', source, 'rev-parse', `HEAD:${relative}`],
        { encoding: 'utf8', stdio: ['ignore', 'pipe', 'ignore'] }).trim();
      const actual = execFileSync('git', ['-C', source, 'hash-object', `--path=${relative}`, file],
        { encoding: 'utf8', stdio: ['ignore', 'pipe', 'ignore'] }).trim();
      if (actual !== pristine)
        throw new Error(`Resolved Git source ${name} has modified license bytes: ${relative}`);
    }
    return;
  }
  if (!info.includes('method=url'))
    throw new Error(`Unknown FetchContent method for ${name}`);
  const url = /^url\(s\)=(.+)$/m.exec(info)?.[1]?.trim();
  const pinnedHash = /^hash=(SHA256|SHA512)=([a-f0-9]+)$/mi.exec(info);
  if (!url || !pinnedHash) throw new Error(`Unpinned downloaded source ${name}`);
  const archives = declaration.map((entry) => archiveDeclaration(entry, name)).filter(Boolean);
  const expectedHash = `${pinnedHash[1].toUpperCase()}=${pinnedHash[2]}`;
  const cacheRoot = /^NOVELTEA_BUILD_CACHE_ROOT:[^=]*=(.+)$/m.exec(cacheContents)?.[1];
  const localArchive = path.isAbsolute(url) ? path.resolve(url) :
    url.startsWith('file://') ? fileURLToPath(url) : null;
  const localCacheArchive = cacheRoot && localArchive &&
    /^dependencies\/source-archive\/[a-f0-9]{64}\/source\.tar\.gz$/.test(
      path.relative(path.resolve(cacheRoot), localArchive).split(path.sep).join('/'));
  const declaredArchive = archives.find((entry) => entry.hash === expectedHash &&
      (entry.url === url || localCacheArchive));
  if (!declaredArchive)
    throw new Error(`Resolved download for ${name} disagrees with CMake URL/hash pin`);
  const archive = localCacheArchive ? localArchive : path.join(prefix,
    declaredArchive.downloadName ?? path.posix.basename(new URL(url).pathname));
  if (!existsSync(archive))
    throw new Error(`Cannot attest extracted ${name} without downloaded archive: ${archive}`);
  const actualHash = createHash(pinnedHash[1].toLowerCase()).update(readFileSync(archive)).digest('hex');
  if (actualHash !== pinnedHash[2].toLowerCase())
    throw new Error(`Downloaded source archive checksum mismatch for ${name}`);
  const archivedPaths = execFileSync('tar', ['-tf', archive], { encoding: 'utf8', maxBuffer: 8 * 1024 * 1024 })
    .split(/\r?\n/).filter(Boolean);
  for (const file of relativeSources) {
    const relative = path.relative(source, file).split(path.sep).join('/');
    const matches = archivedPaths.filter((entry) =>
      entry === relative || entry.split('/').slice(1).join('/') === relative);
    if (matches.length !== 1)
      throw new Error(`Cannot uniquely identify ${name} license ${relative} in resolved archive`);
    const bytes = execFileSync('tar', ['-xOf', archive, matches[0]], { maxBuffer: 2 * 1024 * 1024 });
    if (hash(bytes) !== shaFile(file))
      throw new Error(`Resolved archive ${name} has modified license bytes: ${relative}`);
  }
}

const statusPath = path.join(installed, 'vcpkg', 'status');
if (!android && existsSync(statusPath)) {
  const paragraphs = readFileSync(statusPath, 'utf8').split(/\r?\n\r?\n/);
  const available = paragraphs.map((paragraph) => Object.fromEntries(
    paragraph.split(/\r?\n/).filter((line) => line.includes(': ')).map((line) => {
      const at = line.indexOf(': ');
      return [line.slice(0, at), line.slice(at + 2)];
    }),
  )).filter((item) => item.Package && item.Status === 'install ok installed');
  const cache = path.join(buildRoot, 'CMakeCache.txt');
  const cacheText = existsSync(cache) ? readFileSync(cache, 'utf8') : '';
  const triplet = /^VCPKG_TARGET_TRIPLET:[^=]*=(.+)$/m.exec(cacheText)?.[1];
  const triplets = [...new Set(available.filter((item) => item.Version && !item.Package.startsWith('vcpkg-')).map((item) => item.Architecture))];
  const target = triplet || (triplets.length === 1 ? triplets[0] : null);
  if (!target) throw new Error(`Ambiguous vcpkg target triplet: ${triplets.join(', ')}`);
  const targetEntries = available.filter((item) => item.Architecture === target);
  const candidates = new Map();
  for (const item of targetEntries.filter((entry) => entry.Version)) {
    if (candidates.has(item.Package))
      throw new Error(`Ambiguous installed player dependency ${item.Package} for ${target}`);
    candidates.set(item.Package, item);
  }
  const featureDependencies = new Map();
  const installedFeatures = new Set();
  for (const item of targetEntries.filter((item) => item.Feature)) {
    const key = `${item.Package}:${item.Feature}`;
    if (installedFeatures.has(key))
      throw new Error(`Ambiguous installed player dependency feature ${key} for ${target}`);
    installedFeatures.add(key);
    if (!featureDependencies.has(item.Package)) featureDependencies.set(item.Package, []);
    featureDependencies.get(item.Package).push(item.Depends ?? '');
  }
  const required = new Set();
  function include(name) {
    if (name.startsWith('vcpkg-')) return; // Host-only port helpers, never player runtime code.
    if (required.has(name)) return;
    const item = candidates.get(name);
    if (!item) throw new Error(`Missing installed player dependency ${name} for ${target}`);
    required.add(name);
    // Installed feature paragraphs have no Version field. Their dependency edges
    // still matter (e.g. FreeType's brotli/bzip2 and SDL3's dbus).
    for (const depends of [item.Depends ?? '', ...(featureDependencies.get(name) ?? [])])
      for (const dependency of depends.split(',').map((value) => value.trim().split(/[:[( ]/)[0]).filter(Boolean))
        include(dependency);
  }
  for (const name of exceptions.vcpkgRuntimeRoots) include(name);
  if (devtools && !web) include('imgui');
  if (!web) for (const name of exceptions.vcpkgNativeRoots) include(name);
  if (target.includes('linux'))
    for (const name of exceptions.vcpkgLinuxRoots) include(name);
  const share = path.join(installed, target, 'share');
  for (const name of [...required].sort()) {
    const item = candidates.get(name);
    const source = path.join(share, name, 'copyright');
    const additional = (exceptions.vcpkgAdditionalNotices[name] ?? []).map((file) => path.join(root, file));
    addComponent(name, item.Version, [source, ...additional], `vcpkg:${target}`);
  }
}
const deps = path.join(buildRoot, '_deps');
if (!existsSync(deps) && (android || !existsSync(statusPath)))
  throw new Error(`Missing dependency inventory at ${statusPath} and ${deps}`);
if (ozz && (!existsSync(path.join(deps, 'ozz-src')) || !statSync(path.join(deps, 'ozz-src')).isDirectory()))
  throw new Error('Missing enabled Ozz runtime source dependency.');
if (existsSync(deps)) {
  const androidRequired = new Set([
    'bgfx.cmake', 'fast_float', 'freetype', 'harfbuzz', 'libpng',
    'libunibreak_src', 'lua_src', 'miniaudio', 'miniz', 'noveltea_jsoncons',
    'rmlui', 'sheenbidi', 'sol2', 'twink', 'libwebm', 'libvpx',
    'noveltea_xxhash_source',
  ]);
  if (android && devtools) androidRequired.add('imgui');
  if (android && ozz) androidRequired.add('ozz');
  const observed = new Set();
  for (const entry of readdirSync(deps).filter((name) => name.endsWith('-src')).sort()) {
    const source = path.join(deps, entry);
    if (!statSync(source).isDirectory()) continue;
    const name = entry.slice(0, -4);
    const rule = exceptions.fetched[name];
    if (!rule) throw new Error(`Unclassified CMake source dependency ${name}: add a target applicability rule.`);
    if (rule.player === false || (rule.devtoolsOnly && !devtools)) continue;
    if (rule.requiresOzz && !ozz) continue;
    if (rule.androidOnly && !android) continue;
    if (rule.nativeOnly && web) continue;
    // Linux-only NVDEC/libva headers are fetched for the desktop renderer.
    // They are not linked into Android (or Web) player binaries even when a
    // shared build inventory happens to contain their source directories.
    if (rule.linuxOnly && !linux) continue;
    if (android) {
      if (!androidRequired.has(name))
        throw new Error(`Unclassified Android runtime source dependency ${name}.`);
      observed.add(name);
    }
    if (rule.evidence) {
      const evidence = readFileSync(path.join(source, rule.evidence), 'utf8');
      if (!evidence.includes('Permission is hereby granted') ||
          !evidence.includes('Lua.org, PUC-Rio'))
        throw new Error(`Unable to verify license provenance of ${name} from ${rule.evidence}`);
    }
    if (rule.version) verifyFetchedVersion(name, rule.version);
    const revision = rule.version ?? sourceRevision(source);
    const licenseSources = rule.components
      ? rule.components.flatMap((component) => pickSources(source, component.paths, component.name))
      : pickSources(source, rule.paths, name);
    verifyResolvedFetchedSource(name, source, licenseSources);
    if (rule.components) {
      for (const component of rule.components)
        addComponent(component.name, revision, pickSources(source, component.paths, component.name), entry);
    } else {
      addComponent(rule.name ?? name.replaceAll('_src', ''), revision, pickSources(source, rule.paths, name), entry);
    }
  }
  if (android) for (const name of androidRequired)
    if (!observed.has(name)) throw new Error(`Missing Android runtime source dependency ${name}.`);
}
if (!android && !existsSync(statusPath)) {
  const cache = path.join(buildRoot, 'CMakeCache.txt');
  const cacheText = existsSync(cache) ? readFileSync(cache, 'utf8') : '';
  const emsdkCache = /^EMSDK:[^=]*=(.+)$/m.exec(cacheText)?.[1]?.replaceAll('\\', '/');
  const toolchain = /^CMAKE_TOOLCHAIN_FILE:[^=]*=(.+)$/m.exec(cacheText)?.[1]?.replaceAll('\\', '/');
  const marker = '/upstream/emscripten/';
  const fromToolchain = toolchain?.includes(marker) ? toolchain.slice(0, toolchain.indexOf(marker)) : '';
  const emsdk = emsdkCache || fromToolchain || process.env.EMSDK;
  if (!emsdk) throw new Error('Unable to locate EMSDK to inventory player runtime ports.');
  for (const [name, rule] of Object.entries(exceptions.emscriptenPorts)) {
    const port = path.join(emsdk, 'upstream', 'emscripten', 'cache', 'ports', name);
    if (!existsSync(port)) throw new Error(`Missing required Emscripten port: ${port}`);
    const candidates = readdirSync(port).filter((entry) => statSync(path.join(port, entry)).isDirectory());
    if (candidates.length !== 1) throw new Error(`Ambiguous Emscripten port ${name}: ${candidates.join(', ')}`);
    const source = path.join(port, candidates[0]);
    const match = rule.versionPattern ? new RegExp(rule.versionPattern).exec(candidates[0]) : null;
    if (rule.versionPattern && !match) throw new Error(`Unrecognized Emscripten port source ${source}`);
    addComponent(name, match ? match[1].replaceAll('-', '.') : candidates[0], pickSources(source, rule.paths, name), `emscripten:${name}`);
  }
}

// The bundled system font is a distributed player asset, not a vcpkg dependency.
const font = exceptions.systemFont;
const fontAsset = path.join(root, font.asset);
if (shaFile(fontAsset) !== font.assetSha256)
  throw new Error('Bundled system font changed without updating its license provenance.');
const fontRelative = font.asset.replace(/^engine\/assets\/system\//, '');
if (fontRelative === font.asset)
  throw new Error('Bundled system font must live under engine/assets/system.');
const stagedFont = android
  ? path.join(output, 'source/android/prebuilt-system', fontRelative)
  : path.join(buildRoot, 'runtime-assets/system', fontRelative);
if (!existsSync(stagedFont) || shaFile(stagedFont) !== font.assetSha256)
  throw new Error(`Required bundled system font is missing or mismatched: ${stagedFont}`);
if (!android && existsSync(statusPath)) {
  const packagedFont = path.join(output, 'assets/system', fontRelative);
  if (!existsSync(packagedFont) || shaFile(packagedFont) !== font.assetSha256)
    throw new Error(`Required desktop template font is missing or mismatched: ${packagedFont}`);
}
addComponent(font.name, font.version, font.licenses.map((relative) => path.join(root, relative)), font.asset);
if (android) {
  // The SDL AAR is the only Java/Prefab runtime dependency; Gradle and bundletool
  // belong to template assembly, not to the installed player.
  const aar = path.join(output, 'source/android/app/libs/SDL3-3.4.10.aar');
  if (!existsSync(aar)) throw new Error(`Missing packaged SDL runtime AAR: ${aar}`);
  const packagedLibraries = readdirSync(path.dirname(aar)).filter((name) => /\.(aar|jar)$/i.test(name));
  if (packagedLibraries.length !== 1 || packagedLibraries[0] !== path.basename(aar))
    throw new Error(`Unmapped Android Java/AAR dependency: ${packagedLibraries.join(', ')}`);
  let prefab;
  try {
    prefab = JSON.parse(execFileSync('unzip', ['-p', aar, 'prefab/prefab.json'], { encoding: 'utf8' }));
  } catch { throw new Error(`SDL3 AAR is missing a valid Prefab identity: ${aar}`); }
  if (prefab.name !== 'SDL3' || prefab.version !== '3.4.10')
    throw new Error(`SDL3 AAR identity mismatch: ${JSON.stringify(prefab)}`);
  const sdlLicense = path.join(root, 'cmake/licenses/sdl3-3.4.10-LICENSE.txt');
  addComponent('SDL3', '3.4.10', [sdlLicense], aar);
  const nativeDir = path.join(output, 'source/android/prebuilt-native');
  const abi = readdirSync(nativeDir);
  if (abi.length !== 1) throw new Error('Ambiguous Android native ABI closure.');
  const shipped = readdirSync(path.join(nativeDir, abi[0])).filter((name) => name.endsWith('.so')).sort();
  for (const so of shipped)
    if (!['libnoveltea-player.so', 'libSDL3.so'].includes(so))
      throw new Error(`Unmapped shipped Android native library ${so}: add verified license provenance.`);
  if (!shipped.includes('libSDL3.so') || !shipped.includes('libnoveltea-player.so'))
    throw new Error('Android native dependency closure is incomplete.');
}

notices.sort((a, b) => a.component < b.component ? -1 : a.component > b.component ? 1 : 0);
if (notices.reduce((sum, item) => sum + item.files.length, 0) > 512)
  throw new Error('Engine notice inventory exceeds the runtime viewer limit of 512 entries.');
components.sort((a, b) => a.name < b.name ? -1 : a.name > b.name ? 1 : 0);
if (notices.length !== components.length) throw new Error('SBOM/license component count mismatch.');
mkdirSync(output, { recursive: true });
writeFileSync(path.join(output, 'SBOM.cdx.json'), `${JSON.stringify({
  bomFormat: 'CycloneDX', specVersion: '1.5', version: 1,
  metadata: { component: { type: 'application', name: 'noveltea-player', version } }, components,
}, null, 2)}\n`);
const indexBytes = `${JSON.stringify({
  format: 'noveltea.engine-licenses', components: notices,
}, null, 2)}\n`;
if (Buffer.byteLength(indexBytes) > 1024 * 1024)
  throw new Error('Engine license index exceeds the runtime reader limit of 1 MiB.');
writeFileSync(path.join(output, 'licenses', 'index.json'), indexBytes);
