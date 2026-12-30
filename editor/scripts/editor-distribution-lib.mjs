import { spawn } from 'node:child_process';
import { createHash } from 'node:crypto';
import {
  chmod,
  cp,
  lstat,
  mkdir,
  mkdtemp,
  readFile,
  readdir,
  readlink,
  realpath,
  rename,
  rm,
  stat,
  writeFile,
} from 'node:fs/promises';
import { createRequire } from 'node:module';
import os from 'node:os';
import path from 'node:path';
import process from 'node:process';
import { fileURLToPath } from 'node:url';

import {
  novelTeaDevelopmentVersion,
  readNovelTeaBuildIdentity,
  readNovelTeaVersion,
} from '../../scripts/noveltea-version.mjs';
import { resolvePnpmInvocation } from './pnpm-invocation.mjs';
import { stagePrivateMediaTools, verifyPrivateMediaTools } from './private-media-tools.mjs';
import {
  inspectNodePtyNativeClosure,
  pruneForeignNodePtyPrebuilds,
} from './node-pty-distribution.mjs';

export const editorRoot = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
export const repositoryRoot = path.resolve(editorRoot, '..');
const { version: productVersion, releaseTag: productReleaseTag } =
  readNovelTeaVersion(repositoryRoot);
export const distributionRoot = path.join(editorRoot, 'out', 'electron-builder');
export const previewSourceRoot = path.join(
  repositoryRoot,
  'build',
  'web-editor-preview',
  'apps',
  'editor_preview',
);
export const editorAssetsSourceRoot = path.join(editorRoot, 'assets');
export const EDITOR_STAGE_MANIFEST_SCHEMA = 'noveltea.editor-stage-manifest';
export const EDITOR_STAGE_MANIFEST_SCHEMA_VERSION = 1;
const editorRequire = createRequire(path.join(editorRoot, 'package.json'));
export const EXPECTED_SHARP_VERSION = editorRequire('sharp').versions.sharp;
export const EXPECTED_NODE_PTY_VERSION = editorRequire('node-pty/package.json').version;

export function assertCurrentEditorStageManifest(manifest) {
  if (
    !manifest ||
    typeof manifest !== 'object' ||
    Array.isArray(manifest) ||
    manifest.schema !== EDITOR_STAGE_MANIFEST_SCHEMA ||
    manifest.schemaVersion !== EDITOR_STAGE_MANIFEST_SCHEMA_VERSION
  ) {
    throw new Error(
      `Unsupported stage manifest; expected ${EDITOR_STAGE_MANIFEST_SCHEMA} version ${EDITOR_STAGE_MANIFEST_SCHEMA_VERSION}.`,
    );
  }
  if (!Array.isArray(manifest.files)) throw new Error('Stage manifest files must be an array.');
  for (const [key, folder] of [
    ['enginePreview', 'engine-preview'],
    ['editorAssets', 'editor-assets'],
    ['bin', 'bin'],
    ['authoring', 'authoring'],
  ]) {
    const resource = manifest.resourceRoots?.[key];
    if (
      resource?.path !== `resources/${folder}` ||
      typeof resource.sha256 !== 'string' ||
      !/^[0-9a-f]{64}$/u.test(resource.sha256)
    ) {
      throw new Error(`Unsupported stage manifest resource root: ${key}.`);
    }
  }
  return manifest;
}

export const requiredPreviewFiles = ['index.html', 'index.js', 'index.wasm', 'index.data'];
export const allowedPreviewExtensions = new Set([
  '.css',
  '.data',
  '.gif',
  '.html',
  '.jpeg',
  '.jpg',
  '.js',
  '.json',
  '.mjs',
  '.png',
  '.svg',
  '.ttf',
  '.wasm',
  '.woff',
  '.woff2',
]);

const forbiddenProductionPackages = new Set([
  '@testing-library/react',
  '@testing-library/user-event',
  '@vitejs/plugin-react',
  'electron',
  'electron-builder',
  'jsdom',
  'react',
  'react-dom',
  'tailwindcss',
  'typescript',
  'vite',
  'vite-plus',
  'vitest',
]);

const textExtensions = new Set([
  '.cjs',
  '.css',
  '.html',
  '.js',
  '.json',
  '.map',
  '.mjs',
  '.rml',
  '.rcss',
  '.txt',
  '.xml',
  '.yaml',
  '.yml',
]);

function formatCommand(command, args) {
  return [command, ...args]
    .map((part) => (part.includes(' ') ? JSON.stringify(part) : part))
    .join(' ');
}

export function runCommand(command, args, options = {}) {
  const { cwd = repositoryRoot, env = process.env, label, capture = false } = options;
  if (label) console.log(`[${label}] ${formatCommand(command, args)}`);
  return new Promise((resolve, reject) => {
    const child = spawn(command, args, {
      cwd,
      env,
      stdio: capture ? ['ignore', 'pipe', 'pipe'] : 'inherit',
      windowsHide: true,
    });
    let stdout = '';
    let stderr = '';
    if (capture) {
      child.stdout?.on('data', (chunk) => {
        stdout += chunk.toString();
      });
      child.stderr?.on('data', (chunk) => {
        stderr += chunk.toString();
      });
    }
    child.once('error', reject);
    child.once('exit', (code, signal) => {
      if (code === 0) {
        resolve({ stdout, stderr });
        return;
      }
      const detail = capture && stderr.trim() ? `\n${stderr.trim()}` : '';
      reject(
        new Error(
          `${formatCommand(command, args)} failed (exit=${code ?? 'null'}, signal=${signal ?? 'none'}).${detail}`,
        ),
      );
    });
  });
}

export function runPnpmCommand(args, options = {}) {
  const invocation = resolvePnpmInvocation(args);
  return runCommand(invocation.command, invocation.args, options);
}

export async function pathExists(target) {
  try {
    await lstat(target);
    return true;
  } catch (error) {
    if (error && typeof error === 'object' && error.code === 'ENOENT') return false;
    throw error;
  }
}

export const REQUIRED_REVIEW_MOTION_FILES = Object.freeze([
  'head-turn-stop.vrma',
  'body-turn-stop.vrma',
  'Idle_Talking_Loop.vrma',
  'Walk_Loop.vrma',
  'Sprint_Loop.vrma',
  'NOTICE.txt',
]);

export async function verifyStandaloneNovelTeaCli(cliPath) {
  const home = os.tmpdir();
  const env =
    process.platform === 'win32'
      ? {
          PATH: process.env.SystemRoot ? `${process.env.SystemRoot}\\System32` : '',
          SystemRoot: process.env.SystemRoot ?? '',
          USERPROFILE: home,
        }
      : { HOME: home, LANG: 'C.UTF-8', PATH: '/usr/bin:/bin' };
  const result = await runCommand(cliPath, ['--json', '--version'], {
    cwd: home,
    env,
    capture: true,
  });
  let payload;
  try {
    payload = JSON.parse(result.stdout);
  } catch (error) {
    throw new Error(`Standalone NovelTea CLI returned invalid JSON: ${String(error)}`);
  }
  if (
    payload?.success !== true ||
    payload?.exitCode !== 0 ||
    payload?.version !== productVersion ||
    result.stderr !== ''
  ) {
    throw new Error(
      `Standalone NovelTea CLI version smoke failed: stdout=${JSON.stringify(result.stdout)} stderr=${JSON.stringify(result.stderr)}`,
    );
  }
  const pageCheck = await runCommand(cliPath, ['__verify-review-page', '--json'], {
    cwd: home,
    env,
    capture: true,
  });
  let pagePayload;
  try {
    pagePayload = JSON.parse(pageCheck.stdout);
  } catch (error) {
    throw new Error(
      `Standalone NovelTea CLI review page check returned invalid JSON: ${String(error)}`,
    );
  }
  if (pagePayload?.success !== true || pagePayload?.exitCode !== 0 || pageCheck.stderr !== '') {
    throw new Error(
      `Standalone NovelTea CLI embedded review page check failed: stdout=${JSON.stringify(pageCheck.stdout)} stderr=${JSON.stringify(pageCheck.stderr)}`,
    );
  }
}

export async function readJson(target) {
  return JSON.parse(await readFile(target, 'utf8'));
}

export async function writeJson(target, value) {
  await mkdir(path.dirname(target), { recursive: true });
  await writeFile(target, `${JSON.stringify(value, null, 2)}\n`, 'utf8');
}

async function sha256File(target) {
  const contents = await readFile(target);
  return createHash('sha256').update(contents).digest('hex');
}

export async function collectDistributableArtifacts(outputRoot, platform = process.platform) {
  const expectedSuffixes =
    platform === 'linux'
      ? ['.AppImage', '.deb', '.rpm']
      : platform === 'win32'
        ? ['.exe']
        : platform === 'darwin'
          ? ['.dmg', '.zip']
          : null;
  if (!expectedSuffixes) throw new Error(`Unsupported packaging host: ${platform}`);

  const entries = await readdir(outputRoot, { withFileTypes: true });
  const artifacts = [];
  for (const suffix of expectedSuffixes) {
    const matches = entries.filter(
      (entry) => entry.isFile() && entry.name.toLowerCase().endsWith(suffix.toLowerCase()),
    );
    if (matches.length !== 1) {
      throw new Error(
        `Expected exactly one ${suffix} artifact in ${outputRoot}, found ${matches.length}.`,
      );
    }
    const fileName = matches[0].name;
    const target = path.join(outputRoot, fileName);
    const info = await stat(target);
    artifacts.push({ fileName, size: info.size, sha256: await sha256File(target) });
  }
  return artifacts.sort((left, right) => left.fileName.localeCompare(right.fileName));
}

export async function listTree(root, relativeRoot = '') {
  const absoluteRoot = path.join(root, relativeRoot);
  if (!(await pathExists(absoluteRoot))) return [];
  const records = [];

  async function visit(absolutePath, relativePath) {
    const info = await lstat(absolutePath);
    const normalizedPath = relativePath.split(path.sep).join('/');
    if (info.isSymbolicLink()) {
      const linkTarget = await readlink(absolutePath);
      records.push({
        path: normalizedPath,
        type: 'symlink',
        size: Buffer.byteLength(linkTarget),
        mode: info.mode & 0o777,
        sha256: createHash('sha256').update(linkTarget).digest('hex'),
        linkTarget,
      });
      return;
    }
    if (info.isDirectory()) {
      const entries = await readdir(absolutePath, { withFileTypes: true });
      for (const entry of entries.sort((left, right) => left.name.localeCompare(right.name))) {
        await visit(path.join(absolutePath, entry.name), path.join(relativePath, entry.name));
      }
      return;
    }
    if (!info.isFile()) return;
    records.push({
      path: normalizedPath,
      type: 'file',
      size: info.size,
      mode: info.mode & 0o777,
      sha256: await sha256File(absolutePath),
    });
  }

  await visit(absoluteRoot, relativeRoot);
  return records.filter((record) => record.path.length > 0);
}

function hashRecords(records) {
  const hash = createHash('sha256');
  for (const record of records) {
    hash.update(
      `${record.path}\0${record.type}\0${record.size}\0${record.mode}\0${record.sha256}\0${record.linkTarget ?? ''}\n`,
    );
  }
  return hash.digest('hex');
}

async function getGitRevision() {
  try {
    const { stdout } = await runCommand('git', ['rev-parse', 'HEAD'], {
      cwd: repositoryRoot,
      capture: true,
    });
    return stdout.trim();
  } catch {
    return 'unknown';
  }
}

function normalizeReleaseTag(input) {
  if (!input) return null;
  const tag = input.trim();
  if (!tag) return null;
  if (tag !== productReleaseTag) {
    throw new Error(
      `Release tag ${JSON.stringify(tag)} does not match VERSION ${JSON.stringify(productVersion)}; expected ${productReleaseTag}.`,
    );
  }
  return { releaseTag: productReleaseTag, version: productVersion };
}

export async function resolveBuildIdentity(explicitReleaseTag) {
  const revision = await getGitRevision();
  const release = normalizeReleaseTag(explicitReleaseTag ?? process.env.NOVELTEA_RELEASE_TAG);
  if (release) return { ...release, revision };
  return {
    releaseTag: null,
    version: novelTeaDevelopmentVersion(productVersion, revision),
    revision,
  };
}

async function getElectronMetadata() {
  const editorRequire = createRequire(path.join(editorRoot, 'package.json'));
  const electronPackage = editorRequire('electron/package.json');
  const electronExecutable = editorRequire('electron');
  const { stdout } = await runCommand(
    electronExecutable,
    ['-p', 'JSON.stringify(process.versions)'],
    {
      cwd: editorRoot,
      env: { ...process.env, ELECTRON_RUN_AS_NODE: '1' },
      capture: true,
    },
  );
  const versions = JSON.parse(stdout.trim());
  return {
    electronVersion: electronPackage.version,
    nodeAbi: versions.modules,
    embeddedNodeVersion: versions.node,
  };
}

function expectedNovelTeaCliName(platform = process.platform) {
  return platform === 'win32' ? 'noveltea.exe' : 'noveltea';
}

function expectedUiTestRunnerName(platform = process.platform) {
  return platform === 'win32' ? 'noveltea-engine-worker.exe' : 'noveltea-engine-worker';
}

export function resolveNovelTeaCliSource() {
  const configured = process.env.NOVELTEA_CLI_PATH?.trim();
  if (configured) return path.resolve(configured);
  const toolName = expectedNovelTeaCliName();
  const platformDirectory =
    process.platform === 'win32' ? 'windows' : process.platform === 'darwin' ? 'macos' : 'linux';
  const candidates = [path.join(repositoryRoot, 'build', 'cli', platformDirectory, toolName)];
  return candidates.find((candidate) => {
    try {
      return createRequire(import.meta.url)('node:fs')
        .statSync(candidate)
        .isFile();
    } catch {
      return false;
    }
  });
}

async function copyPreview(destination) {
  for (const required of requiredPreviewFiles) {
    const source = path.join(previewSourceRoot, required);
    if (!(await pathExists(source))) {
      throw new Error(`Required engine-preview file is missing: ${source}`);
    }
  }
  await mkdir(destination, { recursive: true });
  const entries = await readdir(previewSourceRoot, { withFileTypes: true });
  for (const entry of entries.sort((left, right) => left.name.localeCompare(right.name))) {
    if (!entry.isFile()) continue;
    if (!allowedPreviewExtensions.has(path.extname(entry.name).toLowerCase())) continue;
    await cp(path.join(previewSourceRoot, entry.name), path.join(destination, entry.name));
  }
}

async function copyResources(resourcesRoot) {
  const addonSource = process.env.NOVELTEA_AUTHORING_NODE_ADDON?.trim();
  if (!addonSource || !(await pathExists(path.resolve(addonSource)))) {
    throw new Error(
      'Native authoring addon is required for editor distribution. Run node editor/scripts/build-native-authoring-addon.mjs and set NOVELTEA_AUTHORING_NODE_ADDON to the resulting .node file.',
    );
  }
  const addonDestination = path.join(resourcesRoot, 'authoring', 'noveltea-authoring-node.node');
  await mkdir(path.dirname(addonDestination), { recursive: true });
  await cp(path.resolve(addonSource), addonDestination);
  if ((await sha256File(path.resolve(addonSource))) !== (await sha256File(addonDestination))) {
    throw new Error('Staged native authoring addon differs from the certified host binary.');
  }
  const cliSource = resolveNovelTeaCliSource();
  if (!cliSource || !(await pathExists(cliSource))) {
    throw new Error(
      'The NovelTea CLI release binary is missing. Run pnpm run noveltea:build or set NOVELTEA_CLI_PATH.',
    );
  }
  await copyPreview(path.join(resourcesRoot, 'engine-preview'));
  if (!(await pathExists(path.join(editorAssetsSourceRoot, 'internal-preview')))) {
    throw new Error(`Editor assets directory is missing: ${editorAssetsSourceRoot}`);
  }
  await cp(editorAssetsSourceRoot, path.join(resourcesRoot, 'editor-assets'), {
    recursive: true,
    dereference: true,
  });
  await cp(
    path.join(repositoryRoot, 'engine', 'shaders', 'bgfx'),
    path.join(resourcesRoot, 'editor-assets', 'system', 'shaders', 'bgfx'),
    { recursive: true, dereference: true },
  );
  const systemFontSource = path.join(
    repositoryRoot,
    'engine',
    'assets',
    'system',
    'fonts',
    'LiberationSans.ttf',
  );
  const systemFontDestination = path.join(
    resourcesRoot,
    'editor-assets',
    'system',
    'fonts',
    'LiberationSans.ttf',
  );
  await mkdir(path.dirname(systemFontDestination), { recursive: true });
  await cp(systemFontSource, systemFontDestination);
  const nativeSourceRoot = path.dirname(cliSource);
  const uiTestRunnerSource = path.join(nativeSourceRoot, expectedUiTestRunnerName());
  const nativeSystemAssetsSource = path.join(nativeSourceRoot, 'assets', 'system');
  const nativeReviewMotionsSource = path.join(nativeSourceRoot, 'assets', 'review-motions');
  if (!(await pathExists(uiTestRunnerSource))) {
    throw new Error(`The NovelTea UI Test runner is missing: ${uiTestRunnerSource}`);
  }
  if (!(await pathExists(nativeSystemAssetsSource))) {
    throw new Error(`The NovelTea UI Test system assets are missing: ${nativeSystemAssetsSource}`);
  }
  if (!(await pathExists(nativeReviewMotionsSource))) {
    throw new Error(`The NovelTea CLI review motions are missing: ${nativeReviewMotionsSource}`);
  }

  const privateToolsSource = path.join(nativeSourceRoot, 'tools', 'ffmpeg');
  const stagedPrivateToolsRoot = path.join(resourcesRoot, 'tools', 'ffmpeg');
  if (await pathExists(privateToolsSource)) {
    await verifyPrivateMediaTools(privateToolsSource);
    await cp(privateToolsSource, stagedPrivateToolsRoot, { recursive: true });
  } else {
    await stagePrivateMediaTools(resourcesRoot, {
      archivePath: process.env.NOVELTEA_FFMPEG_ARCHIVE,
    });
  }
  if (process.platform !== 'win32')
    await chmod(path.join(stagedPrivateToolsRoot, 'bin', 'ffmpeg'), 0o755);

  const destinationBin = path.join(resourcesRoot, 'bin');
  const destinationCli = path.join(destinationBin, expectedNovelTeaCliName());
  const destinationUiTestRunner = path.join(destinationBin, expectedUiTestRunnerName());
  await mkdir(destinationBin, { recursive: true });
  await cp(cliSource, destinationCli);
  await cp(uiTestRunnerSource, destinationUiTestRunner);
  await cp(nativeSystemAssetsSource, path.join(destinationBin, 'assets', 'system'), {
    recursive: true,
    dereference: true,
  });
  await cp(nativeReviewMotionsSource, path.join(destinationBin, 'assets', 'review-motions'), {
    recursive: true,
    dereference: true,
  });
  if ((await sha256File(cliSource)) !== (await sha256File(destinationCli))) {
    throw new Error('Staged NovelTea CLI bytes differ from the certified source binary.');
  }
  if ((await sha256File(uiTestRunnerSource)) !== (await sha256File(destinationUiTestRunner))) {
    throw new Error('Staged NovelTea UI Test runner bytes differ from the source binary.');
  }
  if (process.platform !== 'win32') {
    await chmod(destinationCli, 0o755);
    await chmod(destinationUiTestRunner, 0o755);
  }
}

async function collectInstalledPackages(appRoot) {
  const nodeModulesRoot = path.join(appRoot, 'node_modules');
  const visited = new Set();
  const packages = new Map();

  async function visit(directory) {
    let canonical;
    try {
      canonical = await realpath(directory);
    } catch {
      return;
    }
    if (visited.has(canonical)) return;
    visited.add(canonical);
    const packageJsonPath = path.join(directory, 'package.json');
    if (await pathExists(packageJsonPath)) {
      const metadata = await readJson(packageJsonPath);
      if (typeof metadata.name === 'string' && typeof metadata.version === 'string') {
        packages.set(`${metadata.name}@${metadata.version}`, {
          name: metadata.name,
          version: metadata.version,
        });
      }
    }
    let entries;
    try {
      entries = await readdir(path.join(directory, 'node_modules'), { withFileTypes: true });
    } catch {
      return;
    }
    for (const entry of entries) {
      if (entry.name === '.bin' || entry.name === '.pnpm') continue;
      const child = path.join(directory, 'node_modules', entry.name);
      if (entry.name.startsWith('@')) {
        for (const scoped of await readdir(child, { withFileTypes: true })) {
          if (scoped.isDirectory() || scoped.isSymbolicLink())
            await visit(path.join(child, scoped.name));
        }
      } else if (entry.isDirectory() || entry.isSymbolicLink()) {
        await visit(child);
      }
    }
  }

  const topEntries = await readdir(nodeModulesRoot, { withFileTypes: true });
  for (const entry of topEntries) {
    if (entry.name === '.bin' || entry.name === '.pnpm') continue;
    const child = path.join(nodeModulesRoot, entry.name);
    if (entry.name.startsWith('@')) {
      for (const scoped of await readdir(child, { withFileTypes: true })) {
        if (scoped.isDirectory() || scoped.isSymbolicLink())
          await visit(path.join(child, scoped.name));
      }
    } else if (entry.isDirectory() || entry.isSymbolicLink()) {
      await visit(child);
    }
  }
  return [...packages.values()].sort((left, right) =>
    `${left.name}@${left.version}`.localeCompare(`${right.name}@${right.version}`),
  );
}

async function pruneTypeOnlyOptionalPeerClosure(appRoot) {
  const virtualStoreRoot = path.join(appRoot, 'node_modules', '.pnpm');
  if (!(await pathExists(virtualStoreRoot))) return;
  const virtualStoreEntries = await readdir(virtualStoreRoot);
  await Promise.all(
    virtualStoreEntries
      .filter((entry) => entry.startsWith('@types+node@') || entry.startsWith('undici-types@'))
      .map((entry) => rm(path.join(virtualStoreRoot, entry), { recursive: true, force: true })),
  );
  await Promise.all([
    rm(path.join(virtualStoreRoot, 'node_modules', '@types'), { recursive: true, force: true }),
    rm(path.join(virtualStoreRoot, 'node_modules', 'undici-types'), {
      recursive: true,
      force: true,
    }),
  ]);
  for (const entry of virtualStoreEntries.filter((name) => name.startsWith('sharp@'))) {
    await rm(path.join(virtualStoreRoot, entry, 'node_modules', '@types'), {
      recursive: true,
      force: true,
    });
  }
  const modulesMetadataPath = path.join(appRoot, 'node_modules', '.modules.yaml');
  if (await pathExists(modulesMetadataPath)) {
    const modulesMetadata = await readJson(modulesMetadataPath);
    if (modulesMetadata.hoistedDependencies) {
      delete modulesMetadata.hoistedDependencies['@types/node@26.1.1'];
      delete modulesMetadata.hoistedDependencies['undici-types@8.3.0'];
    }
    await writeJson(modulesMetadataPath, modulesMetadata);
  }
}

async function preferWasmSharpOnLinux(appRoot) {
  if (process.platform !== 'linux') return;
  const virtualStoreRoot = path.join(appRoot, 'node_modules', '.pnpm');
  const wasmModule = path.join(appRoot, 'node_modules', '@img', 'sharp-wasm32');
  if (!(await pathExists(wasmModule))) {
    throw new Error('Linux Electron distribution requires pinned WebAssembly sharp.');
  }
  // sharp's native Linux libvips and Electron both load GLib into the main
  // process. Their incompatible symbols can segfault Chromium before it
  // produces the smoke marker. The supported sharp WASM backend avoids this
  // shared-library collision while retaining the same sharp API.
  const entries = await readdir(virtualStoreRoot);
  for (const nativePackage of ['sharp-linux-x64', 'sharp-libvips-linux-x64']) {
    for (const entry of entries.filter((name) => name.startsWith(`@img+${nativePackage}@`))) {
      await rm(path.join(virtualStoreRoot, entry), { recursive: true, force: true });
    }
    await rm(path.join(virtualStoreRoot, 'node_modules', '@img', nativePackage), {
      force: true,
    });
    for (const entry of entries.filter((name) => name.startsWith('sharp@'))) {
      await rm(path.join(virtualStoreRoot, entry, 'node_modules', '@img', nativePackage), {
        force: true,
      });
    }
  }
}

async function pruneProductionSourceMaps(appRoot) {
  const records = await listTree(appRoot);
  await Promise.all(
    records
      .filter(
        (record) => record.type === 'file' && path.extname(record.path).toLowerCase() === '.map',
      )
      .map((record) => rm(path.join(appRoot, ...record.path.split('/')), { force: true })),
  );
}

async function runSharpOperation(appRoot) {
  await runCommand(
    process.execPath,
    [path.join(editorRoot, 'scripts', 'verify-staged-sharp.mjs'), appRoot],
    {
      cwd: appRoot,
      label: 'verify-sharp',
    },
  );
}

async function runNodePtyOperation(appRoot) {
  await runCommand(
    process.execPath,
    [path.join(editorRoot, 'scripts', 'verify-staged-node-pty.mjs'), appRoot],
    {
      cwd: appRoot,
      label: 'verify-node-pty',
    },
  );
}

function assertSafePackageMetadata(metadata) {
  if (
    metadata.name !== 'noveltea-editor' ||
    metadata.productName !== 'NovelTea Editor' ||
    metadata.desktopName !== 'org.noveltea.editor.desktop'
  ) {
    throw new Error(
      `Unexpected deployed application identity: ${JSON.stringify({
        name: metadata.name,
        productName: metadata.productName,
        desktopName: metadata.desktopName,
      })}`,
    );
  }
  if (metadata.main !== 'dist-electron/main/main.cjs') {
    throw new Error(`Unexpected deployed main entry: ${metadata.main}`);
  }
  if (metadata.scripts || metadata.devDependencies || metadata.optionalDependencies) {
    throw new Error('Deployed package metadata contains development-only fields.');
  }
  const dependencies = metadata.dependencies ?? {};
  if (
    Object.keys(dependencies).length !== 2 ||
    dependencies.sharp !== EXPECTED_SHARP_VERSION ||
    dependencies['node-pty'] !== EXPECTED_NODE_PTY_VERSION
  ) {
    throw new Error(
      `Unexpected top-level production dependency set: ${JSON.stringify(dependencies)}`,
    );
  }
  const serialized = JSON.stringify(metadata);
  if (/\b(?:workspace|catalog):/i.test(serialized)) {
    throw new Error('Deployed package metadata contains a workspace or catalog protocol.');
  }
  if (serialized.includes(repositoryRoot)) {
    throw new Error('Deployed package metadata contains the source checkout path.');
  }
}

async function assertTextDoesNotLeakSource(stageRoot, records) {
  for (const record of records) {
    if (record.type === 'file' && path.extname(record.path).toLowerCase() === '.map') {
      throw new Error(`Production source map is forbidden in the editor stage: ${record.path}`);
    }
    if (
      record.type === 'file' &&
      /\.(?:ts|tsx|mts|cts)$/i.test(record.path) &&
      !record.path.includes('/node_modules/')
    ) {
      throw new Error(`Raw TypeScript source is forbidden in the editor stage: ${record.path}`);
    }
    if (record.type !== 'file' || record.size > 10 * 1024 * 1024) continue;
    if (!textExtensions.has(path.extname(record.path).toLowerCase())) continue;
    const contents = await readFile(path.join(stageRoot, ...record.path.split('/')), 'utf8');
    if (contents.includes(repositoryRoot)) {
      throw new Error(`Staged file contains the source checkout path: ${record.path}`);
    }
    if (/-----BEGIN (?:RSA |EC |OPENSSH )?PRIVATE KEY-----/.test(contents)) {
      throw new Error(`Staged file contains a private key: ${record.path}`);
    }
  }
}

function assertAllowedApplicationFiles(records) {
  const forbiddenTopLevel =
    /^(?:app\/)?(?:src|test|tests|fixtures|coverage|\.vite|out|forge\.config)/i;
  for (const record of records) {
    const relative = record.path.replace(/^app\//, '');
    if (forbiddenTopLevel.test(record.path)) {
      throw new Error(`Forbidden application path in stage: ${record.path}`);
    }
    if (!relative.startsWith('node_modules/') && !relative.startsWith('dist-electron/')) {
      if (relative !== 'package.json') {
        throw new Error(`Undeclared application file in stage: ${record.path}`);
      }
    }
    if (/\/(?:@types(?:\+|\/)|undici-types(?:@|\/))/i.test(record.path)) {
      throw new Error(`Type-only optional-peer file entered the production stage: ${record.path}`);
    }
    if (/\.(?:node|so(?:\.\d+)*)$|\.(?:dll|dylib)$/i.test(record.path)) {
      const admittedSharp =
        relative.startsWith('node_modules/@img/') || relative.includes('/node_modules/@img/');
      const admittedNodePty =
        relative.startsWith('node_modules/node-pty/') ||
        relative.includes('/node_modules/node-pty/');
      if (!admittedSharp && !admittedNodePty) {
        throw new Error(`Unexpected native runtime file in application stage: ${record.path}`);
      }
    }
  }
}

export async function verifyStage(stageRoot, options = {}) {
  const { verifyManifest = true, runSharp = true } = options;
  const appRoot = path.join(stageRoot, 'app');
  const resourcesRoot = path.join(stageRoot, 'resources');
  const manifestPath = path.join(stageRoot, 'stage-manifest.json');
  const metadata = await readJson(path.join(appRoot, 'package.json'));
  assertSafePackageMetadata(metadata);

  const addonRoot = path.join(resourcesRoot, 'authoring');
  const addonFile = 'noveltea-authoring-node.node';
  if (
    JSON.stringify(await readdir(addonRoot)) !== JSON.stringify([addonFile]) ||
    !(await stat(path.join(addonRoot, addonFile))).isFile()
  ) {
    throw new Error('Staged native authoring addon closure must contain exactly one .node module.');
  }

  for (const required of [
    'dist-electron/main/main.cjs',
    'dist-electron/preload/preload.cjs',
    'dist-electron/renderer/index.html',
  ]) {
    if (!(await pathExists(path.join(appRoot, required)))) {
      throw new Error(`Required staged application file is missing: ${required}`);
    }
  }
  for (const required of requiredPreviewFiles) {
    if (!(await pathExists(path.join(resourcesRoot, 'engine-preview', required)))) {
      throw new Error(`Required staged engine-preview file is missing: ${required}`);
    }
  }
  for (const required of [
    'internal-preview/layout-fragment-host.rml',
    'internal-preview/layout-fragment-host.rcss',
  ]) {
    if (!(await pathExists(path.join(resourcesRoot, 'editor-assets', required)))) {
      throw new Error(`Required staged editor asset is missing: ${required}`);
    }
  }
  const cliPath = path.join(resourcesRoot, 'bin', expectedNovelTeaCliName());
  const cliInfo = await stat(cliPath);
  if (!cliInfo.isFile() || (process.platform !== 'win32' && (cliInfo.mode & 0o111) === 0)) {
    throw new Error(`Staged NovelTea CLI is missing or not executable: ${cliPath}`);
  }
  const binEntries = (await readdir(path.join(resourcesRoot, 'bin'))).sort();
  const expectedBinEntries = [
    'assets',
    expectedNovelTeaCliName(),
    expectedUiTestRunnerName(),
  ].sort();
  if (JSON.stringify(binEntries) !== JSON.stringify(expectedBinEntries)) {
    throw new Error(`Unexpected staged native-tool closure: ${binEntries.join(', ')}`);
  }
  const uiTestRunnerPath = path.join(resourcesRoot, 'bin', expectedUiTestRunnerName());
  const uiTestRunnerInfo = await stat(uiTestRunnerPath);
  if (
    !uiTestRunnerInfo.isFile() ||
    (process.platform !== 'win32' && (uiTestRunnerInfo.mode & 0o111) === 0)
  ) {
    throw new Error(
      `Staged NovelTea UI Test runner is missing or not executable: ${uiTestRunnerPath}`,
    );
  }
  for (const required of [
    'fonts/LiberationSans.ttf',
    'ui/baseline/rmlui-html4.rcss',
    'ui/baseline/noveltea.rcss',
  ]) {
    if (
      !(await pathExists(
        path.join(resourcesRoot, 'bin', 'assets', 'system', ...required.split('/')),
      ))
    ) {
      throw new Error(`Staged NovelTea UI Test system asset is missing: ${required}`);
    }
  }
  for (const required of REQUIRED_REVIEW_MOTION_FILES) {
    if (
      !(await pathExists(path.join(resourcesRoot, 'bin', 'assets', 'review-motions', required)))
    ) {
      throw new Error(`Staged NovelTea CLI review motion asset is missing: ${required}`);
    }
  }
  await verifyStandaloneNovelTeaCli(cliPath);
  await verifyPrivateMediaTools(path.join(resourcesRoot, 'tools', 'ffmpeg'));
  await runCommand(cliPath, ['--json', 'media-tool', 'check'], {
    capture: true,
    env: { ...process.env, NOVELTEA_FFMPEG: undefined },
  });

  const records = [
    ...(await listTree(stageRoot, 'app')),
    ...(await listTree(stageRoot, 'resources')),
  ].sort((left, right) => left.path.localeCompare(right.path));
  assertAllowedApplicationFiles(records.filter((record) => record.path.startsWith('app/')));
  await assertTextDoesNotLeakSource(stageRoot, records);

  const installedPackages = await collectInstalledPackages(appRoot);
  if (
    !installedPackages.some(
      (entry) => entry.name === 'sharp' && entry.version === EXPECTED_SHARP_VERSION,
    )
  ) {
    throw new Error(
      `The staged production closure does not contain sharp ${EXPECTED_SHARP_VERSION}.`,
    );
  }
  if (
    !installedPackages.some(
      (entry) => entry.name === 'node-pty' && entry.version === EXPECTED_NODE_PTY_VERSION,
    )
  ) {
    throw new Error(
      `The staged production closure does not contain node-pty ${EXPECTED_NODE_PTY_VERSION}.`,
    );
  }
  await inspectNodePtyNativeClosure(
    path.join(appRoot, 'node_modules', 'node-pty'),
    process.platform,
    process.arch,
    EXPECTED_NODE_PTY_VERSION,
  );
  for (const entry of installedPackages) {
    if (forbiddenProductionPackages.has(entry.name) || entry.name.startsWith('@types/')) {
      throw new Error(`Development-only package entered the production closure: ${entry.name}`);
    }
  }

  if (verifyManifest) {
    const manifest = assertCurrentEditorStageManifest(await readJson(manifestPath));
    const expected = manifest.files;
    if (JSON.stringify(expected) !== JSON.stringify(records)) {
      throw new Error('Stage manifest file records do not match the staged tree.');
    }
    if (
      manifest.resourceRoots.enginePreview.sha256 !==
      hashRecords(records.filter((record) => record.path.startsWith('resources/engine-preview/')))
    ) {
      throw new Error('Engine-preview resource-root hash mismatch.');
    }
    if (
      manifest.resourceRoots.editorAssets.sha256 !==
      hashRecords(records.filter((record) => record.path.startsWith('resources/editor-assets/')))
    ) {
      throw new Error('Editor-assets resource-root hash mismatch.');
    }
    if (
      manifest.resourceRoots.bin.sha256 !==
      hashRecords(records.filter((record) => record.path.startsWith('resources/bin/')))
    ) {
      throw new Error('Native-tool resource-root hash mismatch.');
    }
    if (
      manifest.resourceRoots.authoring.sha256 !==
      hashRecords(records.filter((record) => record.path.startsWith('resources/authoring/')))
    ) {
      throw new Error('Native authoring resource-root hash mismatch.');
    }
  }
  if (runSharp) {
    await runSharpOperation(appRoot);
    await runNodePtyOperation(appRoot);
  }
  return { metadata, installedPackages, records };
}

async function buildManifest(stageRoot, identity) {
  const electron = await getElectronMetadata();
  const { metadata, installedPackages, records } = await verifyStage(stageRoot, {
    verifyManifest: false,
    runSharp: true,
  });
  return {
    schema: EDITOR_STAGE_MANIFEST_SCHEMA,
    schemaVersion: EDITOR_STAGE_MANIFEST_SCHEMA_VERSION,
    application: {
      name: metadata.name,
      productName: metadata.productName,
      desktopName: metadata.desktopName,
      version: identity.version,
      releaseTag: identity.releaseTag,
    },
    target: {
      platform: process.platform,
      architecture: process.arch,
    },
    runtime: electron,
    buildRevision: identity.revision,
    productionDependencies: installedPackages,
    files: records,
    resourceRoots: {
      enginePreview: {
        path: 'resources/engine-preview',
        sha256: hashRecords(
          records.filter((record) => record.path.startsWith('resources/engine-preview/')),
        ),
      },
      editorAssets: {
        path: 'resources/editor-assets',
        sha256: hashRecords(
          records.filter((record) => record.path.startsWith('resources/editor-assets/')),
        ),
      },
      bin: {
        path: 'resources/bin',
        sha256: hashRecords(records.filter((record) => record.path.startsWith('resources/bin/'))),
      },
      authoring: {
        path: 'resources/authoring',
        sha256: hashRecords(
          records.filter((record) => record.path.startsWith('resources/authoring/')),
        ),
      },
    },
    relocationValidation: {
      performed: false,
      verifiedAt: null,
    },
  };
}

function stageId(identity) {
  const timestamp = new Date().toISOString().replace(/[-:.TZ]/g, '');
  const revision = identity.revision === 'unknown' ? 'unknown' : identity.revision.slice(0, 12);
  return `${identity.version}-${process.platform}-${process.arch}-${revision}-${timestamp}`;
}

export async function createStage(options = {}) {
  const { build = true, keepStage = false, releaseTag } = options;
  const identity = await resolveBuildIdentity(releaseTag);
  const compilerIdentity = readNovelTeaBuildIdentity(repositoryRoot);
  await mkdir(distributionRoot, { recursive: true });
  const transactionRoot = await mkdtemp(path.join(distributionRoot, '.stage-'));
  const transactionStage = path.join(transactionRoot, 'stage');
  const finalStage = path.join(distributionRoot, 'stages', stageId(identity));
  let publishedStage = false;
  try {
    if (build) {
      const buildEnvironment = {
        ...process.env,
        NODE_ENV: 'production',
        NOVELTEA_BUILD_IDENTITY: compilerIdentity,
      };
      await runPnpmCommand(['run', 'build'], {
        cwd: editorRoot,
        label: 'build',
        env: buildEnvironment,
      });
      if (!process.env.NOVELTEA_CLI_PATH?.trim()) {
        await runPnpmCommand(['run', 'noveltea:build'], {
          cwd: editorRoot,
          label: 'noveltea-cli',
          env: buildEnvironment,
        });
      }
    }
    await mkdir(transactionStage, { recursive: true });
    const appRoot = path.join(transactionStage, 'app');
    await runPnpmCommand(['--filter', 'noveltea-editor', '--prod', 'deploy', appRoot], {
      cwd: repositoryRoot,
      label: 'deploy',
    });
    const deployedEntries = await readdir(appRoot);
    await Promise.all(
      deployedEntries
        .filter((entry) => !['package.json', 'dist-electron', 'node_modules'].includes(entry))
        .map((entry) => rm(path.join(appRoot, entry), { recursive: true, force: true })),
    );
    await pruneTypeOnlyOptionalPeerClosure(appRoot);
    await preferWasmSharpOnLinux(appRoot);
    await pruneForeignNodePtyPrebuilds(
      path.join(appRoot, 'node_modules', 'node-pty'),
      process.platform,
      process.arch,
    );
    await pruneProductionSourceMaps(appRoot);
    const editorPackage = await readJson(path.join(editorRoot, 'package.json'));
    const deployedMetadata = {
      name: editorPackage.name,
      productName: editorPackage.productName,
      desktopName: editorPackage.desktopName,
      version: identity.version,
      description: editorPackage.description,
      homepage: editorPackage.homepage,
      repository: editorPackage.repository,
      main: 'dist-electron/main/main.cjs',
      private: true,
      author: editorPackage.author,
      license: editorPackage.license,
      dependencies: { sharp: EXPECTED_SHARP_VERSION, 'node-pty': EXPECTED_NODE_PTY_VERSION },
    };
    await writeJson(path.join(appRoot, 'package.json'), deployedMetadata);
    await copyResources(path.join(transactionStage, 'resources'));
    const manifest = await buildManifest(transactionStage, identity);
    await writeJson(path.join(transactionStage, 'stage-manifest.json'), manifest);
    await verifyStage(transactionStage);

    await mkdir(path.dirname(finalStage), { recursive: true });
    await rename(transactionStage, finalStage);
    publishedStage = true;
    const relocationRoot = await mkdtemp(
      path.join(os.tmpdir(), 'noveltea-editor-relocated-stage-'),
    );
    try {
      const relocatedStage = path.join(relocationRoot, 'stage');
      await cp(finalStage, relocatedStage, {
        recursive: true,
        dereference: false,
        verbatimSymlinks: true,
      });
      await verifyStage(relocatedStage);
      const verifiedAt = new Date().toISOString();
      for (const root of [finalStage, relocatedStage]) {
        const relocatedManifest = await readJson(path.join(root, 'stage-manifest.json'));
        relocatedManifest.relocationValidation = { performed: true, verifiedAt };
        await writeJson(path.join(root, 'stage-manifest.json'), relocatedManifest);
        await verifyStage(root);
      }
    } finally {
      await rm(relocationRoot, { recursive: true, force: true });
    }
    await writeJson(path.join(distributionRoot, 'latest-stage.json'), {
      stageRoot: finalStage,
      version: identity.version,
      releaseTag: identity.releaseTag,
    });
    console.log(`[stage] ${finalStage}`);
    return { stageRoot: finalStage, identity };
  } catch (error) {
    if (keepStage) {
      console.error(`[stage] retained failed transaction at ${transactionRoot}`);
    } else {
      await rm(transactionRoot, { recursive: true, force: true });
      if (publishedStage) await rm(finalStage, { recursive: true, force: true });
    }
    throw error;
  } finally {
    if (!keepStage) await rm(transactionRoot, { recursive: true, force: true });
  }
}

export function packageLayoutForPlatform(appOutDir, platform) {
  if (platform === 'darwin') {
    const appBundle = path.join(appOutDir, 'noveltea-editor.app');
    return {
      appBundle,
      executable: path.join(appBundle, 'Contents', 'MacOS', 'noveltea-editor'),
      resources: path.join(appBundle, 'Contents', 'Resources'),
    };
  }
  return {
    appBundle: appOutDir,
    executable: path.join(
      appOutDir,
      platform === 'win32' ? 'noveltea-editor.exe' : 'noveltea-editor',
    ),
    resources: path.join(appOutDir, 'resources'),
  };
}

export function packageLayout(appOutDir) {
  return packageLayoutForPlatform(appOutDir, process.platform);
}

export async function findPackagedApplication(outputRoot, platform = process.platform) {
  const entries = await readdir(outputRoot, { withFileTypes: true });
  for (const entry of entries) {
    if (!entry.isDirectory()) continue;
    const candidate = packageLayoutForPlatform(path.join(outputRoot, entry.name), platform);
    if (await pathExists(candidate.executable)) return candidate;
  }
  if (platform === 'darwin') {
    const direct = packageLayoutForPlatform(outputRoot, platform);
    if (await pathExists(direct.executable)) return direct;
  }
  throw new Error(`Unable to locate the packaged NovelTea Editor under ${outputRoot}.`);
}
