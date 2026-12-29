import { extractFile, listPackage } from '@electron/asar';
import { FuseState, FuseV1Options, getCurrentFuseWire } from '@electron/fuses';
import { readdir, stat } from 'node:fs/promises';
import path from 'node:path';
import process from 'node:process';

import {
  EXPECTED_NODE_PTY_VERSION,
  EXPECTED_SHARP_VERSION,
  findPackagedApplication,
  packageLayout,
  pathExists,
  requiredPreviewFiles,
  verifyStandaloneNovelTeaCli,
} from './editor-distribution-lib.mjs';
import { inspectNodePtyNativeClosure } from './node-pty-distribution.mjs';
import { verifyPrivateMediaTools } from './private-media-tools.mjs';

const expectedFuses = new Map([
  [FuseV1Options.RunAsNode, FuseState.DISABLE],
  [FuseV1Options.EnableCookieEncryption, FuseState.ENABLE],
  [FuseV1Options.EnableNodeOptionsEnvironmentVariable, FuseState.DISABLE],
  [FuseV1Options.EnableNodeCliInspectArguments, FuseState.DISABLE],
  [FuseV1Options.EnableEmbeddedAsarIntegrityValidation, FuseState.ENABLE],
  [FuseV1Options.OnlyLoadAppFromAsar, FuseState.ENABLE],
  [FuseV1Options.LoadBrowserProcessSpecificV8Snapshot, FuseState.DISABLE],
  [FuseV1Options.GrantFileProtocolExtraPrivileges, FuseState.DISABLE],
  [FuseV1Options.WasmTrapHandlers, FuseState.ENABLE],
]);

function normalizeAsarEntry(entry) {
  return entry
    .replace(/^[/\\]+/, '')
    .split('\\')
    .join('/');
}

export async function findSharpNativeClosure(unpackedRoot, platform = process.platform) {
  const imageRoot = path.join(unpackedRoot, 'node_modules', '@img');
  const packages = await readdir(imageRoot, { withFileTypes: true });
  const sharpPackages = packages
    .filter((entry) => entry.isDirectory() && /^sharp-(?!libvips-)/.test(entry.name))
    .map((entry) => entry.name);
  const libvipsPackages = packages
    .filter((entry) => entry.isDirectory() && entry.name.startsWith('sharp-libvips-'))
    .map((entry) => entry.name);
  if (platform === 'linux') {
    if (
      sharpPackages.length !== 1 ||
      sharpPackages[0] !== 'sharp-wasm32' ||
      libvipsPackages.length !== 0
    ) {
      throw new Error(
        `Linux Electron must package only sharp-wasm32, not native GLib/libvips (sharp=${sharpPackages.join(',')}, libvips=${libvipsPackages.join(',')}).`,
      );
    }
    for (const file of ['lib/sharp-wasm32-0.35.5.node.js', 'lib/sharp-wasm32-0.35.5.node.wasm']) {
      if (!(await pathExists(path.join(imageRoot, 'sharp-wasm32', file)))) {
        throw new Error(`Linux WebAssembly Sharp backend is missing: ${file}`);
      }
    }
    return { sharpPackages, libvipsPackages };
  }
  if (sharpPackages.length === 0) {
    throw new Error('Packaged @img closure contains no Sharp native package.');
  }
  if (platform !== 'win32' && libvipsPackages.length === 0) {
    throw new Error(
      `Packaged @img closure is incomplete (sharp=${sharpPackages.join(',')}, libvips=${libvipsPackages.join(',')}).`,
    );
  }

  async function containsNativeFile(root, pattern) {
    const entries = await readdir(root, { withFileTypes: true });
    for (const entry of entries) {
      const target = path.join(root, entry.name);
      if (entry.isDirectory()) {
        if (await containsNativeFile(target, pattern)) return true;
      } else if (entry.isFile() && pattern.test(entry.name)) {
        return true;
      }
    }
    return false;
  }

  const hasBinding = await Promise.all(
    sharpPackages.map((packageName) =>
      containsNativeFile(path.join(imageRoot, packageName), /\.node$/i),
    ),
  );
  const libraryPackages = platform === 'win32' ? sharpPackages : libvipsPackages;
  const hasLibrary = await Promise.all(
    libraryPackages.map((packageName) =>
      containsNativeFile(
        path.join(imageRoot, packageName),
        platform === 'win32' ? /\.dll$/i : /\.(?:so(?:\.\d+)*)$|\.dylib$/i,
      ),
    ),
  );
  if (!hasBinding.some(Boolean)) throw new Error('No unpacked sharp native binding was found.');
  if (!hasLibrary.some(Boolean)) throw new Error('No unpacked libvips shared library was found.');
  return { sharpPackages, libvipsPackages };
}

export async function findNodePtyNativeClosure(
  unpackedRoot,
  platform = process.platform,
  arch = process.arch,
) {
  return inspectNodePtyNativeClosure(
    path.join(unpackedRoot, 'node_modules', 'node-pty'),
    platform,
    arch,
    EXPECTED_NODE_PTY_VERSION,
  );
}

export async function verifyPackagedEditor(outputOrApplication) {
  let application;
  if (outputOrApplication && typeof outputOrApplication === 'object') {
    application = outputOrApplication;
  } else {
    const target = path.resolve(outputOrApplication);
    const direct = packageLayout(target);
    application = (await pathExists(direct.executable))
      ? direct
      : await findPackagedApplication(target);
  }

  const executableInfo = await stat(application.executable);
  if (!executableInfo.isFile()) throw new Error('Packaged executable is not a file.');
  const appAsar = path.join(application.resources, 'app.asar');
  const unpackedRoot = `${appAsar}.unpacked`;
  if (!(await pathExists(appAsar))) throw new Error(`ASAR archive is missing: ${appAsar}`);
  if (await pathExists(path.join(application.resources, 'app'))) {
    throw new Error('A loose resources/app directory exists despite OnlyLoadAppFromAsar policy.');
  }

  const entries = listPackage(appAsar, { isPack: false }).map(normalizeAsarEntry);
  for (const required of [
    'package.json',
    'dist-electron/main/main.cjs',
    'dist-electron/authoring-worker/native-authoring-worker.cjs',
    'dist-electron/preload/preload.cjs',
    'dist-electron/renderer/index.html',
    'node_modules/sharp/package.json',
    'node_modules/node-pty/package.json',
  ]) {
    if (!entries.includes(required)) throw new Error(`Required ASAR entry is missing: ${required}`);
  }
  for (const entry of entries) {
    if (/^(?:src|test|tests|fixtures|coverage|\.vite|out)\//i.test(entry)) {
      throw new Error(`Development path entered app.asar: ${entry}`);
    }
  }

  const packageMetadata = JSON.parse(extractFile(appAsar, 'package.json').toString('utf8'));
  if (
    packageMetadata.name !== 'noveltea-editor' ||
    packageMetadata.productName !== 'NovelTea Editor' ||
    packageMetadata.desktopName !== 'org.noveltea.editor.desktop' ||
    packageMetadata.main !== 'dist-electron/main/main.cjs'
  ) {
    throw new Error(`Unexpected packaged application metadata: ${JSON.stringify(packageMetadata)}`);
  }
  const dependencies = packageMetadata.dependencies ?? {};
  if (
    Object.keys(dependencies).length !== 2 ||
    dependencies.sharp !== EXPECTED_SHARP_VERSION ||
    dependencies['node-pty'] !== EXPECTED_NODE_PTY_VERSION
  ) {
    throw new Error(
      `Unexpected packaged production dependencies: ${JSON.stringify(dependencies)}.`,
    );
  }
  if (JSON.stringify(packageMetadata).match(/\b(?:workspace|catalog):/i)) {
    throw new Error('Packaged metadata contains a workspace or catalog protocol.');
  }

  for (const required of requiredPreviewFiles) {
    if (!(await pathExists(path.join(application.resources, 'engine-preview', required)))) {
      throw new Error(`Packaged engine-preview resource is missing: ${required}`);
    }
  }
  for (const required of [
    'internal-preview/layout-fragment-host.rml',
    'internal-preview/layout-fragment-host.rcss',
  ]) {
    if (!(await pathExists(path.join(application.resources, 'editor-assets', required)))) {
      throw new Error(`Packaged editor asset is missing: ${required}`);
    }
  }
  const cliName = process.platform === 'win32' ? 'noveltea.exe' : 'noveltea';
  const uiTestRunnerName =
    process.platform === 'win32' ? 'noveltea-engine-worker.exe' : 'noveltea-engine-worker';
  const cliPath = path.join(application.resources, 'bin', cliName);
  const cliInfo = await stat(cliPath);
  if (!cliInfo.isFile() || (process.platform !== 'win32' && (cliInfo.mode & 0o111) === 0)) {
    throw new Error(`Packaged NovelTea CLI is missing or not executable: ${cliPath}`);
  }
  const binEntries = (await readdir(path.join(application.resources, 'bin'))).sort();
  const expectedBinEntries = ['assets', cliName, uiTestRunnerName].sort();
  if (JSON.stringify(binEntries) !== JSON.stringify(expectedBinEntries)) {
    throw new Error(`Unexpected packaged native-tool closure: ${binEntries.join(', ')}`);
  }
  const uiTestRunnerPath = path.join(application.resources, 'bin', uiTestRunnerName);
  const uiTestRunnerInfo = await stat(uiTestRunnerPath);
  if (
    !uiTestRunnerInfo.isFile() ||
    (process.platform !== 'win32' && (uiTestRunnerInfo.mode & 0o111) === 0)
  ) {
    throw new Error(
      `Packaged NovelTea UI Test runner is missing or not executable: ${uiTestRunnerPath}`,
    );
  }
  for (const required of [
    'fonts/LiberationSans.ttf',
    'ui/baseline/rmlui-html4.rcss',
    'ui/baseline/noveltea.rcss',
  ]) {
    if (
      !(await pathExists(
        path.join(application.resources, 'bin', 'assets', 'system', ...required.split('/')),
      ))
    ) {
      throw new Error(`Packaged NovelTea UI Test system asset is missing: ${required}`);
    }
  }
  for (const required of [
    'head-turn-stop.vrma',
    'body-turn-stop.vrma',
    'Idle_Talking_Loop.vrma',
    'Walk_Loop.vrma',
    'Sprint_Loop.vrma',
    'NOTICE.txt',
  ]) {
    if (
      !(await pathExists(
        path.join(application.resources, 'bin', 'assets', 'review-motions', required),
      ))
    ) {
      throw new Error(`Packaged NovelTea CLI review motion asset is missing: ${required}`);
    }
  }
  await verifyStandaloneNovelTeaCli(cliPath);
  await verifyPrivateMediaTools(path.join(application.resources, 'tools', 'ffmpeg'));

  const addonRoot = path.join(application.resources, 'authoring');
  if (
    JSON.stringify(await readdir(addonRoot)) !== JSON.stringify(['noveltea-authoring-node.node']) ||
    !(await stat(path.join(addonRoot, 'noveltea-authoring-node.node'))).isFile()
  ) {
    throw new Error(
      'Packaged native Project authoring addon is missing or has an unexpected closure.',
    );
  }

  for (const required of ['node_modules/sharp/package.json', 'node_modules/sharp/dist/index.cjs']) {
    if (!(await pathExists(path.join(unpackedRoot, ...required.split('/'))))) {
      throw new Error(`Explicitly unpacked sharp file is missing: ${required}`);
    }
  }
  const nativeClosure = await findSharpNativeClosure(unpackedRoot);
  const nodePtyClosure = await findNodePtyNativeClosure(unpackedRoot);

  const fuseWire = await getCurrentFuseWire(application.executable);
  for (const [fuse, expected] of expectedFuses) {
    if (fuseWire[fuse] !== expected) {
      throw new Error(
        `Fuse ${FuseV1Options[fuse]} mismatch: expected ${FuseState[expected]}, received ${FuseState[fuseWire[fuse]] ?? fuseWire[fuse]}.`,
      );
    }
  }

  const result = {
    executable: application.executable,
    resources: application.resources,
    appAsar,
    version: packageMetadata.version,
    asarEntries: entries.length,
    nativeClosure,
    nodePtyClosure,
    fuses: Object.fromEntries(
      [...expectedFuses].map(([fuse]) => [FuseV1Options[fuse], FuseState[fuseWire[fuse]]]),
    ),
  };
  console.log(`[package-verify] ${JSON.stringify(result, null, 2)}`);
  return result;
}

if (
  process.argv[1] &&
  path.resolve(process.argv[1]) === path.resolve(new URL(import.meta.url).pathname)
) {
  const target = process.argv[2];
  if (!target) throw new Error('Usage: node scripts/verify-packaged-editor.mjs <package-output>');
  await verifyPackagedEditor(target);
}
