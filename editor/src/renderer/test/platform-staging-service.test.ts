import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import sharp from 'sharp';
import { afterEach, describe, expect, it } from 'vite-plus/test';
import { stagePlatformExport } from '../../test-support/legacy-platform-export/platform-staging-service';
import {
  PLATFORM_EXPORT_PROFILE_FORMAT,
  TEMPLATE_DESCRIPTOR_FORMAT,
  type PlatformStageRequest,
} from '../../shared/project-schema/platform-export-contracts';
import {
  configureTemplateRegistryRoot,
  templateRootForToken,
} from '../../main/services/template-registry-service';
import { createHash } from 'node:crypto';
import { spawn, spawnSync, type ChildProcess } from 'node:child_process';
import { createContext, Script } from 'node:vm';
import * as ResEdit from 'resedit';
import { installPlayerTemplate } from '../../main/services/template-registry-service';
import {
  configurePlatformFileModeService,
  resetPlatformFileModeService,
} from '../../test-support/legacy-platform-export/platform-host-service';
import { createTemplateLicenseFixture } from './player-template-license-fixture';

const roots: string[] = [];
const nativeSmokePlayerVariant =
  (process.env.NOVELTEA_NATIVE_TEST_PLAYER_VARIANT as 'standard' | 'devtools' | undefined) ??
  'standard';
const nativeSmokeBuildFlavor =
  (process.env.NOVELTEA_NATIVE_TEST_BUILD_FLAVOR as 'debug' | 'release' | undefined) ?? 'release';
const linuxTemplateArchive = process.env.NOVELTEA_LINUX_TEMPLATE_ARCHIVE;
const linuxRuntimePackage = process.env.NOVELTEA_LINUX_RUNTIME_PACKAGE;
const linuxAppImageTool = process.env.NOVELTEA_LINUX_APPIMAGE_TOOL;
const macosTemplateArchive = process.env.NOVELTEA_MACOS_TEMPLATE_ARCHIVE;
const macosRuntimePackage = process.env.NOVELTEA_MACOS_RUNTIME_PACKAGE;
const sha256 = (data: Buffer | string) => createHash('sha256').update(data).digest('hex');

function writeNativeSmokeEvidence(
  target: 'windows' | 'linux' | 'macos',
  checks: string[],
  detail: string,
) {
  const output = process.env.NOVELTEA_NATIVE_SMOKE_EVIDENCE_OUTPUT;
  if (!output) return;
  fs.mkdirSync(path.dirname(output), { recursive: true });
  fs.writeFileSync(
    output,
    `${JSON.stringify(
      {
        format: 'noveltea-platform-native-smoke',
        formatVersion: 1,
        target,
        status: 'passed',
        checks,
        detail,
        test: 'editor/src/renderer/test/platform-staging-service.test.ts',
      },
      null,
      2,
    )}\n`,
  );
}

interface WebPlayerSurfaceMetrics {
  logicalWidth: number;
  logicalHeight: number;
  framebufferWidth: number;
  framebufferHeight: number;
  scaleX: number;
  scaleY: number;
}

type ResolveWebPlayerSurfaceMetrics = (
  cssWidth: number,
  cssHeight: number,
  devicePixelRatio: number,
) => WebPlayerSurfaceMetrics;

function loadWebPlayerSurfaceMetricsResolver(index: string): ResolveWebPlayerSurfaceMetrics {
  const beginMarker = '// BEGIN web-player-surface-metrics';
  const endMarker = '// END web-player-surface-metrics';
  const begin = index.indexOf(beginMarker);
  const end = index.indexOf(endMarker);
  expect(begin).toBeGreaterThanOrEqual(0);
  expect(end).toBeGreaterThan(begin);
  const source = index.slice(begin + beginMarker.length, end);
  const sandbox: {
    resolveWebPlayerSurfaceMetricsForTest?: ResolveWebPlayerSurfaceMetrics;
  } = {};
  new Script(
    `${source}\nglobalThis.resolveWebPlayerSurfaceMetricsForTest = resolveWebPlayerSurfaceMetrics;`,
  ).runInContext(createContext(sandbox));
  if (!sandbox.resolveWebPlayerSurfaceMetricsForTest)
    throw new Error('Web player surface metrics resolver was not loaded.');
  return sandbox.resolveWebPlayerSurfaceMetricsForTest;
}

afterEach(() => {
  resetPlatformFileModeService();
  for (const root of roots.splice(0)) fs.rmSync(root, { recursive: true, force: true });
});

function childExited(child: ChildProcess) {
  return child.exitCode !== null || child.signalCode !== null;
}

function waitForChildExit(child: ChildProcess, timeoutMs: number): Promise<boolean> {
  if (childExited(child)) return Promise.resolve(true);
  return new Promise((resolve) => {
    const onExit = () => {
      clearTimeout(timer);
      resolve(true);
    };
    const timer = setTimeout(() => {
      child.off('exit', onExit);
      resolve(false);
    }, timeoutMs);
    child.once('exit', onExit);
  });
}

function linuxProcessGroupExists(pid: number) {
  try {
    process.kill(-pid, 0);
    return true;
  } catch (error) {
    if ((error as NodeJS.ErrnoException).code === 'ESRCH') return false;
    throw error;
  }
}

async function waitForLinuxProcessGroupExit(pid: number, timeoutMs: number) {
  const deadline = Date.now() + timeoutMs;
  while (Date.now() < deadline) {
    if (!linuxProcessGroupExists(pid)) return true;
    await new Promise((resolve) => setTimeout(resolve, 50));
  }
  return !linuxProcessGroupExists(pid);
}

async function terminateLinuxProcessGroup(child: ChildProcess) {
  const pid = child.pid;
  if (pid === undefined) return;

  if (linuxProcessGroupExists(pid)) process.kill(-pid, 'SIGTERM');
  await waitForChildExit(child, 2_000);
  if (linuxProcessGroupExists(pid)) process.kill(-pid, 'SIGKILL');
  const groupExited = await waitForLinuxProcessGroupExit(pid, 5_000);
  const childProcessExited = await waitForChildExit(child, 5_000);
  if (!groupExited || !childProcessExited)
    throw new Error(`Linux smoke player process group ${pid} did not terminate`);
}

describe.runIf(process.platform === 'linux')('Linux native smoke process cleanup', () => {
  it('terminates surviving descendants before removing the export tree', async () => {
    const root = fs.mkdtempSync(path.join(os.tmpdir(), 'NovelTea cleanup race '));
    roots.push(root);
    const writer = `
      const fs = require('node:fs');
      const path = require('node:path');
      const root = process.env.NOVELTEA_CLEANUP_ROOT;
      process.on('SIGTERM', () => {});
      fs.writeFileSync(path.join(root, 'ready'), 'ready');
      let index = 0;
      setInterval(() => fs.writeFileSync(path.join(root, 'write-' + index++), 'x'), 5);
    `;
    const supervisor = `
      const { spawn } = require('node:child_process');
      spawn(process.execPath, ['-e', process.env.NOVELTEA_CLEANUP_WRITER], { stdio: 'ignore' });
      setInterval(() => {}, 1000);
    `;
    const child = spawn(process.execPath, ['-e', supervisor], {
      detached: true,
      env: {
        ...process.env,
        NOVELTEA_CLEANUP_ROOT: root,
        NOVELTEA_CLEANUP_WRITER: writer,
      },
      stdio: 'ignore',
    });
    const ready = path.join(root, 'ready');
    const deadline = Date.now() + 5_000;
    while (!fs.existsSync(ready) && Date.now() < deadline)
      await new Promise((resolve) => setTimeout(resolve, 25));
    expect(fs.existsSync(ready)).toBe(true);

    await terminateLinuxProcessGroup(child);
    expect(child.pid && linuxProcessGroupExists(child.pid)).toBe(false);
    expect(() => fs.rmSync(root, { recursive: true, force: true })).not.toThrow();
  }, 10_000);
});

function configureModeFallbackHost() {
  configurePlatformFileModeService(async (_filePath, fallback) => fallback);
}
async function fixture() {
  const root = fs.mkdtempSync(path.join(os.tmpdir(), 'nt-stage-'));
  roots.push(root);
  configureTemplateRegistryRoot(path.join(root, 'registry'));
  const templateToken = 'linux-x64/build-1';
  const templateRoot = templateRootForToken(templateToken);
  fs.mkdirSync(path.join(templateRoot, 'bin'), { recursive: true });
  fs.writeFileSync(path.join(templateRoot, 'bin/player'), 'player', { mode: 0o755 });
  const licenseFixture = createTemplateLicenseFixture(templateRoot);
  const sha = (data: Buffer | string) => createHash('sha256').update(data).digest('hex');
  const player = fs.readFileSync(path.join(templateRoot, 'bin/player'));
  const mode = 0o755;
  const descriptor = {
    format: TEMPLATE_DESCRIPTOR_FORMAT,
    formatVersion: 1,
    templateId: 'linux-x64',
    buildId: 'build-1',
    engineVersion: '1',
    platform: 'linux',
    architecture: 'x64',
    minimumPlatformVersion: 'provisional',
    graphicsBackends: ['opengl'],
    shaderVariants: ['glsl-330'],
    compiledProjectFormatVersion: 1,
    playerRuntimeApiVersion: 1,
    compiledFeatures: [],
    capabilities: [],
    buildFlavor: 'release',
    playerVariant: 'standard',
    packageAccessModes: ['sidecar'],
    files: [
      { path: 'bin/player', size: player.length, mode, sha256: sha(player), role: 'player' },
      ...licenseFixture.files,
    ],
    runtimeDependencies: [...licenseFixture.runtimeDependencies],
    linuxNeeded: [],
    linuxRpaths: [],
    artifacts: {
      archive: 'linux.tar.gz',
      symbols: 'linux-symbols.tar.gz',
      sbom: 'SBOM.cdx.json',
      notices: 'licenses/index.json',
    },
    provenance: { provider: 'local', source: 'test' },
    host: { assembly: 'any', requiresToolchain: false, tools: [] },
  };
  const descriptorData = Buffer.from(JSON.stringify(descriptor));
  fs.writeFileSync(path.join(templateRoot, 'template.json'), descriptorData);
  fs.writeFileSync(
    path.join(templateRoot, '.noveltea-template.json'),
    JSON.stringify({
      format: 'noveltea.template-registry',
      templateId: 'linux-x64',
      buildId: 'build-1',
      descriptorSha256: sha(descriptorData),
      archiveSha256: 'a'.repeat(64),
      installedAt: new Date().toISOString(),
      origin: 'test',
      trust: 'local-untrusted',
      verified: true,
    }),
  );
  const packagePath = path.join(root, 'game.ntpkg');
  fs.writeFileSync(packagePath, 'package');
  const iconSourcePath = path.join(root, 'icon.png');
  await sharp({ create: { width: 1024, height: 1024, channels: 4, background: '#ff0000' } })
    .png()
    .toFile(iconSourcePath);
  const request: PlatformStageRequest = {
    operationId: 'one',
    profile: {
      format: PLATFORM_EXPORT_PROFILE_FORMAT,
      id: 'linux',
      label: 'Linux',
      target: 'linux',
      architecture: 'x64',
      packageAccess: 'sidecar',
      buildFlavor: 'release',
      compression: 'default',
      includeDebugSymbols: false,
      excludeUnusedAssets: true,
      includeShaderSources: false,
      localization: { locales: ['en'], defaultLocale: 'en', quality: 'release' },
      assetMemory: { kind: 'builtin', preset: 'balanced' },
      desktop: { artifact: 'tar', executableName: 'game' },
    },
    templateToken,
    outputDirectory: path.join(root, 'out'),
    packagePath,
    iconSourcePath,
    runtimePackageEvidence: {
      sourceFingerprint: 'fnv1a:12345678',
      packageSha256: sha(Buffer.from('package')),
    },
    identity: {
      displayName: 'Game',
      applicationId: 'com.example.game',
      saveNamespace: 'com.example.game',
      versionName: '1',
      defaultLocale: 'en-US',
    },
    display: {
      aspectRatio: { width: 16, height: 9 },
      orientation: 'landscape',
      barColor: '#000000',
    },
    runtimeDisplay: {
      referenceResolution: { width: 1920, height: 1080 },
      worldRasterPolicy: 'capped',
      barColor: '#000000',
    },
    accessibility: {
      uiScale: { enabled: true, minimum: 1, maximum: 2 },
      textScale: { enabled: true, minimum: 1, maximum: 2 },
    },
    playerRuntimeApiVersion: 1,
  };
  return { root, request, templateRoot };
}

function outputBytes(root: string, prefix = ''): Record<string, string> {
  const result: Record<string, string> = {};
  for (const entry of fs.readdirSync(path.join(root, prefix), { withFileTypes: true })) {
    const relative = path.posix.join(prefix.split(path.sep).join('/'), entry.name);
    if (entry.isDirectory()) Object.assign(result, outputBytes(root, relative));
    else result[relative] = fs.readFileSync(path.join(root, relative)).toString('base64');
  }
  return result;
}

describe('platform staging service', () => {
  it('creates missing output parent directories', async () => {
    const { root, request } = await fixture();
    request.outputDirectory = path.join(root, 'dist', 'nested', 'game');
    expect(fs.existsSync(path.dirname(request.outputDirectory))).toBe(false);
    const result = await stagePlatformExport(request);
    expect(result.success, JSON.stringify(result.diagnostics)).toBe(true);
    expect(fs.existsSync(request.outputDirectory)).toBe(true);
    expect(fs.existsSync(`${request.outputDirectory}.tar.gz`)).toBe(true);
  });

  it('resolves a named project asset-memory policy into the deployment manifest', async () => {
    const { request } = await fixture();
    request.assetMemoryPolicies = [
      {
        id: 'constrained',
        label: 'Constrained',
        basePreset: 'low',
        overrides: {
          gpuBytes: 80 * 1024 * 1024,
          warmGpuBytes: 10 * 1024 * 1024,
        },
      },
    ];
    request.profile.assetMemory = { kind: 'policy', policyId: 'constrained' };

    const result = await stagePlatformExport(request);
    expect(result.success, JSON.stringify(result.diagnostics)).toBe(true);
    const manifest = JSON.parse(
      fs.readFileSync(path.join(request.outputDirectory, 'export-manifest.json'), 'utf8'),
    ) as {
      deployment: {
        assetMemory: {
          preset: string;
          preparedCpuBytes: number;
          gpuBytes: number;
          warmPreparedCpuBytes: number;
          warmGpuBytes: number;
          warmAudioBytes: number;
        };
      };
    };
    expect(manifest.deployment.assetMemory).toMatchObject({
      preset: 'custom',
      preparedCpuBytes: 64 * 1024 * 1024,
      gpuBytes: 80 * 1024 * 1024,
      warmPreparedCpuBytes: 13_421_772,
      warmGpuBytes: 10 * 1024 * 1024,
      warmAudioBytes: 6_710_886,
    });
    const playerConfig = JSON.parse(
      fs.readFileSync(path.join(request.outputDirectory, 'bin/player.json'), 'utf8'),
    ) as { assetMemory: Record<string, unknown> };
    expect(playerConfig.assetMemory).toMatchObject(manifest.deployment.assetMemory);
  });

  it('builds deterministic provenance and replaces a previous output', async () => {
    const { request } = await fixture();
    fs.mkdirSync(request.outputDirectory);
    fs.writeFileSync(path.join(request.outputDirectory, 'old'), 'old');
    const first = await stagePlatformExport(request);
    expect(first.success, JSON.stringify(first.diagnostics)).toBe(true);
    expect(fs.existsSync(path.join(request.outputDirectory, 'old'))).toBe(false);
    expect(first.manifest?.files.every((entry) => /^[0-9a-f]{64}$/.test(entry.sha256))).toBe(true);
    for (const relative of ['licenses/index.json', 'licenses/fixture-dependency--license.txt']) {
      expect(
        fs.readFileSync(path.join(request.outputDirectory, 'assets/system', relative)),
      ).toEqual(fs.readFileSync(path.join(request.outputDirectory, relative)));
      expect(
        first.manifest?.files.some((entry) => entry.path === `assets/system/${relative}`),
      ).toBe(true);
    }
    const firstBytes = outputBytes(request.outputDirectory);
    const second = await stagePlatformExport({ ...request, operationId: 'two' });
    expect(second.manifest).toEqual(first.manifest);
    expect(outputBytes(request.outputDirectory)).toEqual(firstBytes);
    expect(
      JSON.parse(
        fs.readFileSync(path.join(request.outputDirectory, 'export-manifest.json'), 'utf8'),
      ).deployment.applicationId,
    ).toBe('com.example.game');
    expect(
      JSON.parse(fs.readFileSync(path.join(request.outputDirectory, 'bin/player.json'), 'utf8'))
        .defaultLocale,
    ).toBe('en-US');
    expect(
      JSON.parse(fs.readFileSync(path.join(request.outputDirectory, 'bin/player.json'), 'utf8'))
        .package.path,
    ).toBe('game.ntpkg');
    expect(
      (first.manifest?.files.find((entry) => entry.path === 'game')?.mode ?? 0) & 0o111,
    ).not.toBe(0);
    if (process.platform !== 'win32')
      expect(fs.statSync(path.join(request.outputDirectory, 'game')).mode & 0o111).not.toBe(0);
    expect(fs.existsSync(`${request.outputDirectory}.tar.gz`)).toBe(true);
    expect(
      fs.existsSync(
        path.join(request.outputDirectory, 'share/applications/com.example.game.desktop'),
      ),
    ).toBe(true);
    expect(
      fs.existsSync(
        path.join(request.outputDirectory, 'share/icons/hicolor/512x512/apps/com.example.game.png'),
      ),
    ).toBe(true);
  });

  it('does not publish staged output when the final pinned-input check fails', async () => {
    const { request } = await fixture();
    fs.mkdirSync(request.outputDirectory);
    fs.writeFileSync(path.join(request.outputDirectory, 'old'), 'old');

    const result = await stagePlatformExport(
      request,
      async () =>
        "Pinned external Asset 'assets/background.png' changed while export work was running.",
    );

    expect(result.success).toBe(false);
    expect(result.diagnostics).toEqual(
      expect.arrayContaining([expect.objectContaining({ code: 'platform-export-input-drift' })]),
    );
    expect(fs.readFileSync(path.join(request.outputDirectory, 'old'), 'utf8')).toBe('old');
    expect(fs.existsSync(`${request.outputDirectory}.tar.gz`)).toBe(false);
  });

  it('emits a ZIP when the Linux profile selects the ZIP artifact', async () => {
    const { request } = await fixture();
    if (request.profile.target !== 'linux') throw new Error('Expected Linux fixture profile.');
    request.profile = {
      ...request.profile,
      desktop: { ...request.profile.desktop, artifact: 'zip' },
    };
    const result = await stagePlatformExport(request);
    expect(result.success, JSON.stringify(result.diagnostics)).toBe(true);
    expect(result.archivePath).toBe(`${request.outputDirectory}.zip`);
    expect(fs.readFileSync(result.archivePath!).readUInt32LE(0)).toBe(0x04034b50);
    expect(fs.existsSync(`${request.outputDirectory}.tar.gz`)).toBe(false);
  });

  it('preserves verified template modes when the host filesystem cannot represent them', async () => {
    const { request, templateRoot } = await fixture();
    fs.chmodSync(path.join(templateRoot, 'bin/player'), 0o644);
    configureModeFallbackHost();
    const result = await stagePlatformExport(request);
    expect(result.success, JSON.stringify(result.diagnostics)).toBe(true);
    expect(
      (result.manifest?.files.find((entry) => entry.path === 'game')?.mode ?? 0) & 0o111,
    ).not.toBe(0);
    if (process.platform !== 'win32')
      expect(fs.statSync(path.join(request.outputDirectory, 'game')).mode & 0o111).not.toBe(0);
  });

  it('rejects sandbox content without touching previous output', async () => {
    const { request, templateRoot } = await fixture();
    fs.writeFileSync(path.join(templateRoot, 'bin/player'), 'tampered');
    fs.mkdirSync(request.outputDirectory);
    fs.writeFileSync(path.join(request.outputDirectory, 'keep'), 'yes');
    const result = await stagePlatformExport(request);
    expect(result.success).toBe(false);
    expect(result.diagnostics.some((item) => item.code === 'invalid-installed-template')).toBe(
      true,
    );
    expect(fs.readFileSync(path.join(request.outputDirectory, 'keep'), 'utf8')).toBe('yes');
  });

  it('rejects missing icons and mismatched runtime package evidence', async () => {
    const { request } = await fixture();
    const notReady = await stagePlatformExport({
      ...request,
      runtimePackageEvidence: {
        ...request.runtimePackageEvidence,
        packageSha256: '0'.repeat(64),
      },
    });
    expect(notReady.success).toBe(false);
    expect(
      notReady.diagnostics.some((item) => item.code === 'runtime-package-fingerprint-mismatch'),
    ).toBe(true);

    const missingIcon = await stagePlatformExport({
      ...request,
      operationId: 'missing-icon',
      iconSourcePath: undefined,
    });
    expect(missingIcon.success).toBe(false);
    expect(missingIcon.diagnostics.some((item) => item.code === 'missing-icon')).toBe(true);
  });

  it('emits an isolated, content-hashed Web directory and ZIP', async () => {
    const { root, request } = await fixture();
    const registry = path.join(root, 'web-registry');
    configureTemplateRegistryRoot(registry);
    const templateToken = 'web-wasm32/build-1';
    const templateRoot = templateRootForToken(templateToken);
    fs.mkdirSync(templateRoot, { recursive: true });
    fs.writeFileSync(path.join(templateRoot, 'player.js'), 'console.log("release player")');
    fs.writeFileSync(path.join(templateRoot, 'player.wasm'), Buffer.from([0, 97, 115, 109]));
    fs.writeFileSync(path.join(templateRoot, 'player.data'), 'system assets');
    const licenseFixture = createTemplateLicenseFixture(templateRoot);
    const sha = (data: Buffer | string) => createHash('sha256').update(data).digest('hex');
    const entries = ['player.js', 'player.wasm', 'player.data'].map((file) => {
      const data = fs.readFileSync(path.join(templateRoot, file));
      return {
        path: file,
        size: data.length,
        mode: fs.statSync(path.join(templateRoot, file)).mode & 0o777,
        sha256: sha(data),
      };
    });
    const descriptor = {
      format: TEMPLATE_DESCRIPTOR_FORMAT,
      formatVersion: 1,
      templateId: 'web-wasm32',
      buildId: 'build-1',
      engineVersion: '1',
      platform: 'web',
      architecture: 'wasm32',
      minimumPlatformVersion: 'modern',
      graphicsBackends: ['webgl2'],
      shaderVariants: ['essl-300'],
      compiledProjectFormatVersion: 1,
      playerRuntimeApiVersion: 1,
      compiledFeatures: ['web-single-threaded'],
      capabilities: [],
      buildFlavor: 'release',
      playerVariant: 'standard',
      packageAccessModes: ['web-fetch'],
      files: [...entries, ...licenseFixture.files],
      runtimeDependencies: [
        { path: 'player.data', kind: 'asset' },
        ...licenseFixture.runtimeDependencies,
      ],
      artifacts: {
        archive: 'web.zip',
        symbols: 'web-symbols.zip',
        sbom: 'SBOM.cdx.json',
        notices: 'licenses/index.json',
      },
      provenance: { provider: 'local', source: 'test' },
      host: { assembly: 'any', requiresToolchain: false, tools: [] },
    };
    const descriptorData = Buffer.from(JSON.stringify(descriptor));
    fs.writeFileSync(path.join(templateRoot, 'template.json'), descriptorData);
    fs.writeFileSync(
      path.join(templateRoot, '.noveltea-template.json'),
      JSON.stringify({
        format: 'noveltea.template-registry',
        templateId: 'web-wasm32',
        buildId: 'build-1',
        descriptorSha256: sha(descriptorData),
        archiveSha256: 'a'.repeat(64),
        installedAt: new Date().toISOString(),
        origin: 'test',
        trust: 'local-untrusted',
        verified: true,
      }),
    );
    const webRequest: PlatformStageRequest = {
      ...request,
      operationId: 'web',
      templateToken,
      outputDirectory: path.join(root, 'web-out'),
      profile: {
        format: PLATFORM_EXPORT_PROFILE_FORMAT,
        id: 'web',
        label: 'Web',
        target: 'web',
        architecture: 'wasm32',
        packageAccess: 'web-fetch',
        buildFlavor: 'release',
        compression: 'default',
        includeDebugSymbols: false,
        excludeUnusedAssets: true,
        includeShaderSources: false,
        localization: { locales: ['en'], defaultLocale: 'en', quality: 'release' },
        assetMemory: { kind: 'builtin', preset: 'balanced' },
        web: {
          artifact: 'directory-zip',
          threaded: false,
          pwa: true,
          display: 'standalone',
          basePath: '/games/tea/',
          serviceWorker: 'offline',
        },
      },
      identity: {
        ...request.identity,
        shortName: 'Tea',
        themeColor: '#112233',
        backgroundColor: '#000000',
      },
    };
    const result = await stagePlatformExport(webRequest);
    expect(result.success).toBe(true);
    expect(result.archivePath && fs.existsSync(result.archivePath)).toBe(true);
    const names = fs.readdirSync(webRequest.outputDirectory);
    expect(names.some((name) => /^player\.[0-9a-f]{16}\.js$/.test(name))).toBe(true);
    expect(names.some((name) => /^game\.[0-9a-f]{16}\.ntpkg$/.test(name))).toBe(true);
    expect(names.some((name) => /^player\.[0-9a-f]{16}\.data$/.test(name))).toBe(true);
    expect(
      fs.readFileSync(path.join(webRequest.outputDirectory, 'assets/system/licenses/index.json')),
    ).toEqual(fs.readFileSync(path.join(templateRoot, 'licenses/index.json')));
    expect(
      fs.readFileSync(
        path.join(
          webRequest.outputDirectory,
          'assets/system/licenses/fixture-dependency--license.txt',
        ),
      ),
    ).toEqual(fs.readFileSync(path.join(templateRoot, 'licenses/fixture-dependency--license.txt')));
    const offlineAssets = fs.readFileSync(
      path.join(webRequest.outputDirectory, 'service-worker.js'),
      'utf8',
    );
    expect(offlineAssets).toContain('assets/system/licenses/index.json');
    expect(offlineAssets).toContain('assets/system/licenses/fixture-dependency--license.txt');
    const index = fs.readFileSync(path.join(webRequest.outputDirectory, 'index.html'), 'utf8');
    expect(index).toContain('Module._noveltea_player_resize(r.logicalWidth,r.logicalHeight');
    expect(index).toContain('Module._noveltea_player_backbuffer_width()');
    expect(index).toContain('Module._noveltea_player_backbuffer_height()');
    expect(index).toContain('new ResizeObserver(measureCanvas).observe(document.body)');
    expect(index).toContain('if(!runtimeReady){if(canvas.width!==resize.framebufferWidth)');
    expect(index).toContain("canvas.style.width=r.cssWidth*capacityWidth/r.framebufferWidth+'px'");
    expect(index).toContain("window.matchMedia('(resolution: '+currentDevicePixelRatio()+'dppx)')");
    expect(index).toContain(
      "dprMediaQuery.addEventListener('change',handleDevicePixelRatioChange,{once:true})",
    );
    expect(index).toContain("window.addEventListener('pageshow',measureCanvas)");
    expect(index).toContain("document.addEventListener('visibilitychange'");
    expect(index).toContain("const requestedRmluiSnap=(params.get('rmluiSnap')||'all')");
    expect(index).toContain(
      "const renderPerf=['1','true','yes'].includes((params.get('renderPerf')||'').toLowerCase())",
    );
    expect(index).toContain("const args=['--rmlui-snap',rmluiSnap]");
    expect(index).toContain("if(renderPerf)args.push('--render-perf')");

    const resolveSurface = loadWebPlayerSurfaceMetricsResolver(index);
    const oneX = resolveSurface(600, 400, 1);
    const twoX = resolveSurface(600, 400, 2);
    expect(oneX).toEqual({
      logicalWidth: 600,
      logicalHeight: 400,
      framebufferWidth: 600,
      framebufferHeight: 400,
      scaleX: 1,
      scaleY: 1,
    });
    expect(twoX).toEqual({
      logicalWidth: 600,
      logicalHeight: 400,
      framebufferWidth: 1200,
      framebufferHeight: 800,
      scaleX: 2,
      scaleY: 2,
    });
    expect(twoX.logicalWidth).toBe(oneX.logicalWidth);
    expect(twoX.logicalHeight).toBe(oneX.logicalHeight);

    const zoomed = resolveSurface(480.25, 320.25, 1.25);
    expect(zoomed.logicalWidth).toBe(480);
    expect(zoomed.logicalHeight).toBe(320);
    expect(zoomed.framebufferWidth).toBe(600);
    expect(zoomed.framebufferHeight).toBe(400);
    const player = JSON.parse(
      fs.readFileSync(path.join(webRequest.outputDirectory, 'player.json'), 'utf8'),
    );
    expect(player.package.path).toMatch(/^game\.[0-9a-f]{16}\.ntpkg$/);
    const manifest = JSON.parse(
      fs.readFileSync(path.join(webRequest.outputDirectory, 'manifest.webmanifest'), 'utf8'),
    );
    expect(manifest.start_url).toBe('/games/tea/');
    expect(manifest.id).toBe('/com.example.game');
    expect(
      manifest.icons.every((icon: { src: string }) => /\.[0-9a-f]{16}\.png$/.test(icon.src)),
    ).toBe(true);
    const worker = fs.readFileSync(
      path.join(webRequest.outputDirectory, 'service-worker.js'),
      'utf8',
    );
    expect(worker).toContain('noveltea-com.example.game-');
    expect(
      fs.readFileSync(path.join(webRequest.outputDirectory, 'DEPLOYMENT.md'), 'utf8'),
    ).toContain('Cross-origin isolation: not required');
    expect(result.webMetrics?.uncompressedPackageBytes).toBeGreaterThan(0);

    const threadedDescriptorData = Buffer.from(
      JSON.stringify({ ...descriptor, compiledFeatures: ['web-threads'] }),
    );
    fs.writeFileSync(path.join(templateRoot, 'template.json'), threadedDescriptorData);
    fs.writeFileSync(
      path.join(templateRoot, '.noveltea-template.json'),
      JSON.stringify({
        format: 'noveltea.template-registry',
        templateId: 'web-wasm32',
        buildId: 'build-1',
        descriptorSha256: sha(threadedDescriptorData),
        archiveSha256: 'a'.repeat(64),
        installedAt: new Date().toISOString(),
        origin: 'test',
        trust: 'local-untrusted',
        verified: true,
      }),
    );
    const threadedOutput = path.join(root, 'web-threads-out');
    if (webRequest.profile.target !== 'web')
      throw new Error('Expected the Web staging request profile.');
    const threadedResult = await stagePlatformExport({
      ...webRequest,
      operationId: 'web-threads',
      outputDirectory: threadedOutput,
      profile: {
        ...webRequest.profile,
        web: { ...webRequest.profile.web, threaded: true },
      },
    });
    expect(threadedResult.success).toBe(true);
    const threadedDeployment = fs.readFileSync(path.join(threadedOutput, 'DEPLOYMENT.md'), 'utf8');
    expect(threadedDeployment).toContain('Cross-origin isolation: required');
    expect(threadedDeployment).toContain('Cross-Origin-Opener-Policy: same-origin');
    expect(threadedDeployment).toContain('Cross-Origin-Embedder-Policy: require-corp');
  });

  it('finalizes a Windows GUI player and publishes symbols separately', async () => {
    const { root, request } = await fixture();
    const registry = path.join(root, 'windows-registry');
    configureTemplateRegistryRoot(registry);
    const templateToken = 'windows-x64/build-1';
    const templateRoot = templateRootForToken(templateToken);
    fs.mkdirSync(path.join(templateRoot, 'bin'), { recursive: true });
    const executable = ResEdit.NtExecutable.createEmpty(false, false);
    fs.writeFileSync(path.join(templateRoot, 'bin/player.exe'), Buffer.from(executable.generate()));
    fs.writeFileSync(path.join(templateRoot, 'bin/runtime.dll'), 'declared dependency');
    fs.writeFileSync(path.join(templateRoot, 'player.pdb'), 'symbols');
    const licenseFixture = createTemplateLicenseFixture(templateRoot);
    const sha = (data: Buffer | string) => createHash('sha256').update(data).digest('hex');
    const entries = [
      { path: 'bin/player.exe', role: 'player' },
      { path: 'bin/runtime.dll', role: 'native-dependency' },
      { path: 'player.pdb', role: 'symbol' },
    ].map(({ path: file, role }) => {
      const data = fs.readFileSync(path.join(templateRoot, file));
      return {
        path: file,
        role,
        size: data.length,
        mode: fs.statSync(path.join(templateRoot, file)).mode & 0o777,
        sha256: sha(data),
      };
    });
    const descriptor = {
      format: TEMPLATE_DESCRIPTOR_FORMAT,
      formatVersion: 1,
      templateId: 'windows-x64',
      buildId: 'build-1',
      engineVersion: '1',
      platform: 'windows',
      architecture: 'x64',
      minimumPlatformVersion: '10',
      graphicsBackends: ['opengl'],
      shaderVariants: ['glsl-330'],
      compiledProjectFormatVersion: 1,
      playerRuntimeApiVersion: 1,
      compiledFeatures: [],
      capabilities: [],
      buildFlavor: 'release',
      playerVariant: 'standard',
      packageAccessModes: ['sidecar'],
      files: [...entries, ...licenseFixture.files],
      runtimeDependencies: [
        { path: 'bin/runtime.dll', kind: 'library' },
        ...licenseFixture.runtimeDependencies,
      ],
      windowsImports: ['kernel32.dll', 'mfplat.dll', 'runtime.dll'],
      artifacts: {
        archive: 'windows.zip',
        symbols: 'windows-symbols.zip',
        sbom: 'SBOM.cdx.json',
        notices: 'licenses/index.json',
      },
      provenance: { provider: 'local', source: 'test' },
      host: { assembly: 'any', requiresToolchain: false, tools: [] },
    };
    const descriptorData = Buffer.from(JSON.stringify(descriptor));
    fs.writeFileSync(path.join(templateRoot, 'template.json'), descriptorData);
    fs.writeFileSync(
      path.join(templateRoot, '.noveltea-template.json'),
      JSON.stringify({
        format: 'noveltea.template-registry',
        templateId: 'windows-x64',
        buildId: 'build-1',
        descriptorSha256: sha(descriptorData),
        archiveSha256: 'a'.repeat(64),
        installedAt: new Date().toISOString(),
        origin: 'test',
        trust: 'local-untrusted',
        verified: true,
      }),
    );
    const windowsRequest: PlatformStageRequest = {
      ...request,
      operationId: 'windows',
      templateToken,
      outputDirectory: path.join(root, 'windows out Ω'),
      profile: {
        format: PLATFORM_EXPORT_PROFILE_FORMAT,
        id: 'windows',
        label: 'Windows',
        target: 'windows',
        architecture: 'x64',
        packageAccess: 'sidecar',
        buildFlavor: 'release',
        compression: 'default',
        includeDebugSymbols: true,
        excludeUnusedAssets: true,
        includeShaderSources: false,
        localization: { locales: ['en'], defaultLocale: 'en', quality: 'release' },
        assetMemory: { kind: 'builtin', preset: 'balanced' },
        desktop: { artifact: 'zip', executableName: 'Tea Game' },
      },
      identity: { ...request.identity, displayName: 'Tea Game', versionName: '1.2.3' },
      windowsSigning: {
        command: process.execPath,
        args: ['-e', "require('fs').appendFileSync(process.argv[1], 'SIGNED')", '{subject}'],
        verifyCommand: process.execPath,
        verifyArgs: [
          '-e',
          "if(!require('fs').readFileSync(process.argv[1]).subarray(-6).equals(Buffer.from('SIGNED')))process.exit(1)",
          '{subject}',
        ],
      },
    };
    // Media Foundation is an OS import; unknown third-party imports must still fail.
    const descriptorPath = path.join(templateRoot, 'template.json');
    const receiptPath = path.join(templateRoot, '.noveltea-template.json');
    const originalReceipt = fs.readFileSync(receiptPath);
    const unknownDescriptor = Buffer.from(
      JSON.stringify({
        ...descriptor,
        windowsImports: [...descriptor.windowsImports, 'vendorcodec.dll'],
      }),
    );
    fs.writeFileSync(descriptorPath, unknownDescriptor);
    fs.writeFileSync(
      receiptPath,
      JSON.stringify({
        ...JSON.parse(originalReceipt.toString()),
        descriptorSha256: sha(unknownDescriptor),
      }),
    );
    const unresolved = await stagePlatformExport({
      ...windowsRequest,
      operationId: 'windows-unknown-import',
      outputDirectory: path.join(root, 'windows unknown import'),
    });
    expect(unresolved.success).toBe(false);
    expect(unresolved.diagnostics.map((item) => item.message)).toContain(
      'Windows player has unresolved non-system DLL imports: vendorcodec.dll',
    );
    fs.writeFileSync(descriptorPath, descriptorData);
    fs.writeFileSync(receiptPath, originalReceipt);

    const result = await stagePlatformExport(windowsRequest);
    expect(result.success).toBe(true);
    expect(result.archivePath && fs.existsSync(result.archivePath)).toBe(true);
    expect(result.symbolArchivePath && fs.existsSync(result.symbolArchivePath)).toBe(true);
    expect(fs.existsSync(path.join(windowsRequest.outputDirectory, 'Tea Game.exe'))).toBe(true);
    expect(fs.existsSync(path.join(windowsRequest.outputDirectory, 'player.pdb'))).toBe(false);
    const outputExe = ResEdit.NtExecutable.from(
      fs.readFileSync(path.join(windowsRequest.outputDirectory, 'Tea Game.exe')),
    );
    const resources = ResEdit.NtExecutableResource.from(outputExe);
    expect(outputExe.newHeader.optionalHeader.subsystem).toBe(2);
    expect(ResEdit.Resource.IconGroupEntry.fromEntries(resources.entries).length).toBeGreaterThan(
      0,
    );
    expect(
      ResEdit.Resource.VersionInfo.fromEntries(resources.entries)[0]?.getStringValues({
        lang: 1033,
        codepage: 1200,
      }).ProductName,
    ).toBe('Tea Game');
    const applicationManifest = resources.getResourceEntriesAsString(24, 1)[0]?.[1] ?? '';
    expect(applicationManifest).toContain('longPathAware');
    expect(applicationManifest).toContain('{8e0f7a12-bfb3-4fe8-b9a5-48fd50a15a9a}');
    expect(applicationManifest).not.toContain('{4f476546-9377-4f76-855a-22e1bb7d2ce6}');
    expect(
      fs
        .readFileSync(path.join(windowsRequest.outputDirectory, 'Tea Game.exe'))
        .subarray(-6)
        .toString(),
    ).toBe('SIGNED');
    const metadata = JSON.parse(
      fs.readFileSync(path.join(windowsRequest.outputDirectory, 'WINDOWS_METADATA.json'), 'utf8'),
    );
    expect(metadata.resourceMutationComplete).toBe(true);
    expect(metadata.signingCommandHook.configured).toBe(true);
    const signingReport = JSON.parse(
      fs.readFileSync(path.join(windowsRequest.outputDirectory, 'SIGNING_REPORT.json'), 'utf8'),
    );
    expect(signingReport).toMatchObject({
      platform: 'windows',
      templateBuildId: 'build-1',
      signed: true,
      verified: true,
    });
    expect(signingReport.subjects.map((item: { path: string }) => item.path)).toEqual([
      'bin/runtime.dll',
      'Tea Game.exe',
    ]);
    const manifest = JSON.parse(
      fs.readFileSync(path.join(windowsRequest.outputDirectory, 'export-manifest.json'), 'utf8'),
    );
    const executableEntry = manifest.files.find(
      (entry: { path: string }) => entry.path === 'Tea Game.exe',
    );
    expect(executableEntry.sha256).toBe(
      createHash('sha256')
        .update(fs.readFileSync(path.join(windowsRequest.outputDirectory, 'Tea Game.exe')))
        .digest('hex'),
    );
  });

  it('assembles a macOS app bundle with capability-scoped metadata and separate dSYM output', async () => {
    const { root, request } = await fixture();
    const registry = path.join(root, 'macos-registry');
    configureTemplateRegistryRoot(registry);
    const templateToken = 'macos-arm64/build-1';
    const templateRoot = templateRootForToken(templateToken);
    fs.mkdirSync(path.join(templateRoot, 'bin'), { recursive: true });
    fs.mkdirSync(path.join(templateRoot, 'assets/system/fonts'), { recursive: true });
    fs.mkdirSync(path.join(templateRoot, 'symbols/noveltea-player.dSYM/Contents/Resources/DWARF'), {
      recursive: true,
    });
    fs.writeFileSync(path.join(templateRoot, 'bin/player'), 'mach-o-player', { mode: 0o755 });
    fs.writeFileSync(path.join(templateRoot, 'assets/system/fonts/LiberationSans.ttf'), 'font');
    fs.writeFileSync(
      path.join(
        templateRoot,
        'symbols/noveltea-player.dSYM/Contents/Resources/DWARF/noveltea-player',
      ),
      'symbols',
    );
    const sha = (data: Buffer | string) => createHash('sha256').update(data).digest('hex');
    const sourceFiles = [
      { path: 'bin/player', role: 'player', mode: 0o755 },
      { path: 'assets/system/fonts/LiberationSans.ttf', role: 'system-asset', mode: 0o644 },
      {
        path: 'symbols/noveltea-player.dSYM/Contents/Resources/DWARF/noveltea-player',
        role: 'symbol',
        mode: 0o644,
      },
    ];
    const entries = sourceFiles.map((item) => {
      const data = fs.readFileSync(path.join(templateRoot, item.path));
      return { ...item, size: data.length, sha256: sha(data) };
    });
    const licenseFixture = createTemplateLicenseFixture(templateRoot);
    const descriptor = {
      format: TEMPLATE_DESCRIPTOR_FORMAT,
      formatVersion: 1,
      templateId: 'macos-arm64',
      buildId: 'build-1',
      engineVersion: '1',
      platform: 'macos',
      architecture: 'arm64',
      minimumPlatformVersion: 'macOS 11',
      graphicsBackends: ['metal'],
      shaderVariants: ['metal'],
      compiledProjectFormatVersion: 1,
      playerRuntimeApiVersion: 1,
      compiledFeatures: [],
      capabilities: ['network.client', 'microphone'],
      buildFlavor: 'release',
      playerVariant: 'standard',
      packageAccessModes: ['bundle-resource'],
      files: [...entries, ...licenseFixture.files],
      runtimeDependencies: [
        { path: 'bin/player', kind: 'library' },
        { path: 'assets/system/fonts/LiberationSans.ttf', kind: 'asset' },
        ...licenseFixture.runtimeDependencies,
      ],
      macosDependencies: ['/usr/lib/libSystem.B.dylib'],
      macosRpaths: [],
      macosMachO: [
        {
          path: 'bin/player',
          dependencies: ['/usr/lib/libSystem.B.dylib'],
          rpaths: [],
          uuid: '00000000-0000-0000-0000-000000000001',
        },
      ],
      artifacts: {
        archive: 'macos.tar.gz',
        symbols: 'macos-symbols.tar.gz',
        sbom: 'SBOM.cdx.json',
        notices: 'licenses/index.json',
      },
      provenance: { provider: 'local', source: 'test' },
      host: { assembly: 'any', requiresToolchain: false, tools: [] },
    };
    const descriptorData = Buffer.from(JSON.stringify(descriptor));
    fs.writeFileSync(path.join(templateRoot, 'template.json'), descriptorData);
    fs.writeFileSync(
      path.join(templateRoot, '.noveltea-template.json'),
      JSON.stringify({
        format: 'noveltea.template-registry',
        templateId: 'macos-arm64',
        buildId: 'build-1',
        descriptorSha256: sha(descriptorData),
        archiveSha256: 'a'.repeat(64),
        installedAt: new Date().toISOString(),
        origin: 'test',
        trust: 'local-untrusted',
        verified: true,
      }),
    );
    const macRequest: PlatformStageRequest = {
      ...request,
      operationId: 'macos',
      templateToken,
      outputDirectory: path.join(root, 'Tea Game.app'),
      profile: {
        format: PLATFORM_EXPORT_PROFILE_FORMAT,
        id: 'macos',
        label: 'macOS',
        target: 'macos',
        architecture: 'arm64',
        packageAccess: 'bundle-resource',
        buildFlavor: 'release',
        compression: 'default',
        includeDebugSymbols: true,
        excludeUnusedAssets: true,
        includeShaderSources: false,
        localization: { locales: ['en'], defaultLocale: 'en', quality: 'release' },
        assetMemory: { kind: 'builtin', preset: 'balanced' },
        desktop: { artifact: 'app-bundle', executableName: 'TeaGame' },
      },
      capabilities: [],
      identity: {
        ...request.identity,
        displayName: 'Tea Game',
        shortName: 'Tea',
        versionName: '1.2.3',
        defaultLocale: 'en-US',
      },
    };
    const result = await stagePlatformExport(macRequest);
    expect(result.success, JSON.stringify(result.diagnostics)).toBe(true);
    expect(result.artifacts?.some((item) => item.kind === 'app-bundle')).toBe(true);
    expect(fs.existsSync(path.join(macRequest.outputDirectory, 'Contents/MacOS/TeaGame'))).toBe(
      true,
    );
    expect(
      fs.existsSync(path.join(macRequest.outputDirectory, 'Contents/Resources/player.json')),
    ).toBe(true);
    expect(
      fs.existsSync(path.join(macRequest.outputDirectory, 'Contents/Resources/game.ntpkg')),
    ).toBe(true);
    expect(
      fs.existsSync(path.join(macRequest.outputDirectory, 'Contents/Resources/AppIcon.icns')),
    ).toBe(true);
    const plist = fs.readFileSync(
      path.join(macRequest.outputDirectory, 'Contents/Info.plist'),
      'utf8',
    );
    expect(plist).toContain('<string>com.example.game</string>');
    expect(plist).toContain('<key>LSMinimumSystemVersion</key>\n  <string>11.0</string>');
    expect(plist).not.toContain('NSMicrophoneUsageDescription');
    expect(
      fs.existsSync(
        path.join(macRequest.outputDirectory, 'Contents/Resources/NovelTea.entitlements'),
      ),
    ).toBe(false);
    expect(result.archivePath && fs.existsSync(result.archivePath)).toBe(true);
    const archiveListing = spawnSync('cmake', ['-E', 'tar', 'tf', result.archivePath!], {
      encoding: 'utf8',
    });
    expect(archiveListing.status, archiveListing.stderr).toBe(0);
    expect(archiveListing.stdout).toContain('Tea Game.app/Contents/Info.plist');
    expect(result.symbolArchivePath && fs.existsSync(result.symbolArchivePath)).toBe(true);
    expect(fs.existsSync(path.join(macRequest.outputDirectory, 'symbols'))).toBe(false);

    const microphoneOutput = path.join(root, 'Tea Game Microphone.app');
    const microphone = await stagePlatformExport({
      ...macRequest,
      operationId: 'macos-microphone',
      outputDirectory: microphoneOutput,
      capabilities: ['microphone'],
      identity: {
        ...macRequest.identity,
        macosMicrophoneUsageDescription: 'Voice input is used for spoken choices.',
      },
    });
    expect(microphone.success, JSON.stringify(microphone.diagnostics)).toBe(true);
    const microphonePlist = fs.readFileSync(
      path.join(microphoneOutput, 'Contents/Info.plist'),
      'utf8',
    );
    expect(microphonePlist).toContain('NSMicrophoneUsageDescription');
    expect(microphonePlist).toContain('Voice input is used for spoken choices.');
    expect(
      fs.existsSync(path.join(microphoneOutput, 'Contents/Resources/NovelTea.entitlements')),
    ).toBe(false);
  });

  it('preserves the previous macOS artifact set when a DMG hook fails', async () => {
    const { root, request } = await fixture();
    const registry = path.join(root, 'macos-rollback-registry');
    configureTemplateRegistryRoot(registry);
    const templateToken = 'macos-arm64/build-rollback';
    const templateRoot = templateRootForToken(templateToken);
    fs.mkdirSync(path.join(templateRoot, 'bin'), { recursive: true });
    fs.writeFileSync(path.join(templateRoot, 'bin/player'), 'mach-o-player', { mode: 0o755 });
    const licenseFixture = createTemplateLicenseFixture(templateRoot);
    const sha = (data: Buffer | string) => createHash('sha256').update(data).digest('hex');
    const player = fs.readFileSync(path.join(templateRoot, 'bin/player'));
    const descriptor = {
      format: TEMPLATE_DESCRIPTOR_FORMAT,
      formatVersion: 1,
      templateId: 'macos-arm64',
      buildId: 'build-rollback',
      engineVersion: '1',
      platform: 'macos',
      architecture: 'arm64',
      minimumPlatformVersion: 'macOS 11',
      graphicsBackends: ['metal'],
      shaderVariants: ['metal'],
      compiledProjectFormatVersion: 1,
      playerRuntimeApiVersion: 1,
      compiledFeatures: [],
      capabilities: [],
      buildFlavor: 'release',
      playerVariant: 'standard',
      packageAccessModes: ['bundle-resource'],
      files: [
        {
          path: 'bin/player',
          role: 'player',
          mode: 0o755,
          size: player.length,
          sha256: sha(player),
        },
        ...licenseFixture.files,
      ],
      runtimeDependencies: [
        { path: 'bin/player', kind: 'library' },
        ...licenseFixture.runtimeDependencies,
      ],
      macosDependencies: ['/usr/lib/libSystem.B.dylib'],
      macosRpaths: [],
      macosMachO: [
        {
          path: 'bin/player',
          dependencies: ['/usr/lib/libSystem.B.dylib'],
          rpaths: [],
          uuid: '00000000-0000-0000-0000-000000000002',
        },
      ],
      artifacts: {
        archive: 'macos.tar.gz',
        symbols: 'macos-symbols.tar.gz',
        sbom: 'SBOM.cdx.json',
        notices: 'licenses/index.json',
      },
      provenance: { provider: 'local', source: 'test' },
      host: { assembly: 'any', requiresToolchain: false, tools: [] },
    };
    const descriptorData = Buffer.from(JSON.stringify(descriptor));
    fs.writeFileSync(path.join(templateRoot, 'template.json'), descriptorData);
    fs.writeFileSync(
      path.join(templateRoot, '.noveltea-template.json'),
      JSON.stringify({
        format: 'noveltea.template-registry',
        templateId: 'macos-arm64',
        buildId: 'build-rollback',
        descriptorSha256: sha(descriptorData),
        archiveSha256: 'a'.repeat(64),
        installedAt: new Date().toISOString(),
        origin: 'test',
        trust: 'local-untrusted',
        verified: true,
      }),
    );
    const outputDirectory = path.join(root, 'Rollback Game.app');
    fs.mkdirSync(outputDirectory);
    fs.writeFileSync(path.join(outputDirectory, 'keep'), 'old-app');
    fs.writeFileSync(`${outputDirectory}.zip`, 'old-zip');
    fs.writeFileSync(path.join(root, 'Rollback Game.dmg'), 'old-dmg');
    const result = await stagePlatformExport({
      ...request,
      operationId: 'macos-rollback',
      templateToken,
      outputDirectory,
      profile: {
        format: PLATFORM_EXPORT_PROFILE_FORMAT,
        id: 'macos',
        label: 'macOS',
        target: 'macos',
        architecture: 'arm64',
        packageAccess: 'bundle-resource',
        buildFlavor: 'release',
        compression: 'default',
        includeDebugSymbols: false,
        excludeUnusedAssets: true,
        includeShaderSources: false,
        localization: { locales: ['en'], defaultLocale: 'en', quality: 'release' },
        assetMemory: { kind: 'builtin', preset: 'balanced' },
        desktop: { artifact: 'app-bundle', executableName: 'Game' },
      },
      macosDmg: { command: process.execPath, args: ['-e', 'process.exit(7)'] },
    });
    expect(result.success).toBe(false);
    expect(result.diagnostics.some((item) => item.code === 'staging-failed')).toBe(true);
    expect(fs.readFileSync(path.join(outputDirectory, 'keep'), 'utf8')).toBe('old-app');
    expect(fs.readFileSync(`${outputDirectory}.zip`, 'utf8')).toBe('old-zip');
    expect(fs.readFileSync(path.join(root, 'Rollback Game.dmg'), 'utf8')).toBe('old-dmg');
  });
});

const windowsTemplateArchive = process.env.NOVELTEA_WINDOWS_TEMPLATE_ARCHIVE;
const windowsRuntimePackage = process.env.NOVELTEA_WINDOWS_RUNTIME_PACKAGE;

describe.runIf(process.platform === 'win32' && !!windowsTemplateArchive && !!windowsRuntimePackage)(
  'Windows portable export native smoke',
  () => {
    it('launches the real finalized export from Unicode/space paths and an unrelated working directory', async () => {
      const root = fs.mkdtempSync(path.join(os.tmpdir(), 'NovelTea Windows export 茶 '));
      roots.push(root);
      const registryRoot = path.join(root, 'template registry');
      configureTemplateRegistryRoot(registryRoot);
      const installed = await installPlayerTemplate({
        archivePath: windowsTemplateArchive!,
        origin: 'release-ci-smoke',
      });
      expect(installed.success, installed.diagnostics.map((item) => item.message).join('\n')).toBe(
        true,
      );
      expect(installed.entry).toBeDefined();

      const iconSourcePath = path.join(root, 'icon source.png');
      await sharp({
        create: { width: 1024, height: 1024, channels: 4, background: '#553399' },
      })
        .png()
        .toFile(iconSourcePath);
      const saveNamespace = `com.noveltea.windows-smoke-${Date.now()}`;
      const outputDirectory = path.join(root, 'Exported Game 茶');
      const result = await stagePlatformExport({
        operationId: 'windows-native-smoke',
        profile: {
          format: PLATFORM_EXPORT_PROFILE_FORMAT,
          id: 'windows-native-smoke',
          label: 'Windows native smoke',
          target: 'windows',
          architecture: 'x64',
          packageAccess: 'sidecar',
          buildFlavor: nativeSmokeBuildFlavor,
          playerVariant: nativeSmokePlayerVariant,
          compression: 'default',
          includeDebugSymbols: true,
          excludeUnusedAssets: true,
          includeShaderSources: false,
          localization: { locales: ['en'], defaultLocale: 'en', quality: 'release' },
          assetMemory: { kind: 'builtin', preset: 'balanced' },
          desktop: { artifact: 'zip', executableName: 'Tea Game 茶' },
        },
        templateToken: `${installed.entry!.templateId}/${installed.entry!.buildId}`,
        outputDirectory,
        packagePath: windowsRuntimePackage!,
        iconSourcePath,
        runtimePackageEvidence: {
          sourceFingerprint: 'fnv1a:12345678',
          packageSha256: sha256(fs.readFileSync(windowsRuntimePackage!)),
        },
        identity: {
          displayName: 'Tea Game 茶',
          applicationId: 'com.noveltea.windows-smoke',
          saveNamespace,
          versionName: '1.0.0',
          defaultLocale: 'en-US',
        },
        display: {
          aspectRatio: { width: 16, height: 9 },
          orientation: 'landscape',
          barColor: '#000000',
        },
        runtimeDisplay: {
          referenceResolution: { width: 1920, height: 1080 },
          worldRasterPolicy: 'capped',
          barColor: '#000000',
        },
        accessibility: {
          uiScale: { enabled: true, minimum: 1, maximum: 2 },
          textScale: { enabled: true, minimum: 1, maximum: 2 },
        },
        playerRuntimeApiVersion: 1,
      });
      expect(result.success, result.diagnostics.map((item) => item.message).join('\n')).toBe(true);
      expect(result.archivePath && fs.existsSync(result.archivePath)).toBe(true);
      expect(result.symbolArchivePath && fs.existsSync(result.symbolArchivePath)).toBe(true);

      const executable = path.join(outputDirectory, 'Tea Game 茶.exe');
      const unrelatedWorkingDirectory = fs.mkdtempSync(
        path.join(os.tmpdir(), 'NovelTea unrelated cwd '),
      );
      roots.push(unrelatedWorkingDirectory);
      const child = spawn(executable, [], {
        cwd: unrelatedWorkingDirectory,
        windowsHide: false,
        env: { ...process.env, NOVELTEA_PLAYER_HEADLESS_ERRORS: '1' },
        stdio: ['ignore', 'pipe', 'pipe'],
      });
      let stdout = '';
      let stderr = '';
      let spawnError: Error | undefined;
      child.stdout?.setEncoding('utf8');
      child.stderr?.setEncoding('utf8');
      child.stdout?.on('data', (chunk: string) => {
        stdout += chunk;
      });
      child.stderr?.on('data', (chunk: string) => {
        stderr += chunk;
      });
      child.on('error', (error) => {
        spawnError = error;
      });
      const logPath = path.join(
        process.env.APPDATA!,
        'NovelTea',
        saveNamespace,
        'logs',
        'player.log',
      );
      try {
        const deadline = Date.now() + 20_000;
        let log = '';
        while (Date.now() < deadline) {
          if (fs.existsSync(logPath)) {
            log = fs.readFileSync(logPath, 'utf8');
            if (log.includes('NovelTea player starting')) break;
          }
          if (child.exitCode !== null || spawnError) break;
          await new Promise((resolve) => setTimeout(resolve, 250));
        }
        const launchDiagnostics = `exit=${child.exitCode}\nspawnError=${spawnError?.message ?? ''}\nstdout=${stdout}\nstderr=${stderr}`;
        expect(log, launchDiagnostics).toContain('NovelTea player starting Tea Game 茶 1.0.0');
        expect(log, launchDiagnostics).not.toContain('Engine initialization failed');
        expect(child.exitCode, launchDiagnostics).toBeNull();
      } finally {
        if (child.exitCode === null) {
          child.kill();
          await Promise.race([
            new Promise<void>((resolve) => child.once('exit', () => resolve())),
            new Promise<void>((resolve) => setTimeout(resolve, 5_000)),
          ]);
        }
        fs.rmSync(path.join(process.env.APPDATA!, 'NovelTea', saveNamespace), {
          recursive: true,
          force: true,
        });
      }
      const windowsMetadata = JSON.parse(
        fs.readFileSync(path.join(outputDirectory, 'WINDOWS_METADATA.json'), 'utf8'),
      );
      expect(windowsMetadata.resourceMutationComplete).toBe(true);
      const outputExe = ResEdit.NtExecutable.from(fs.readFileSync(executable));
      const resources = ResEdit.NtExecutableResource.from(outputExe);
      expect(outputExe.newHeader.optionalHeader.subsystem).toBe(2);
      expect(resources.getResourceEntriesAsString(24, 1)[0]?.[1]).toContain('longPathAware');
      writeNativeSmokeEvidence(
        'windows',
        ['windows-native-launch', 'windows-resource-metadata'],
        'Finalized Windows portable export launched from an unrelated working directory and its PE resource metadata was verified.',
      );
    }, 30_000);
  },
);

describe.runIf(
  process.platform === 'linux' &&
    !!linuxTemplateArchive &&
    !!linuxRuntimePackage &&
    !!linuxAppImageTool,
)('Linux portable export native smoke', () => {
  it('launches the real finalized export from Unicode/space paths and an unrelated working directory', async () => {
    const root = fs.mkdtempSync(path.join(os.tmpdir(), 'NovelTea Linux export 茶 '));
    roots.push(root);
    configureTemplateRegistryRoot(path.join(root, 'template registry'));
    const installed = await installPlayerTemplate({
      archivePath: linuxTemplateArchive!,
      origin: 'release-ci-smoke',
    });
    expect(installed.success, installed.diagnostics.map((item) => item.message).join('\n')).toBe(
      true,
    );
    expect(installed.entry).toBeDefined();

    const iconSourcePath = path.join(root, 'icon source.png');
    await sharp({
      create: { width: 1024, height: 1024, channels: 4, background: '#553399' },
    })
      .png()
      .toFile(iconSourcePath);
    const saveNamespace = `com.noveltea.linux-smoke-${Date.now()}`;
    const outputDirectory = path.join(root, 'Exported Game 茶');
    const result = await stagePlatformExport({
      operationId: 'linux-native-smoke',
      profile: {
        format: PLATFORM_EXPORT_PROFILE_FORMAT,
        id: 'linux-native-smoke',
        label: 'Linux native smoke',
        target: 'linux',
        architecture: 'x64',
        packageAccess: 'sidecar',
        buildFlavor: nativeSmokeBuildFlavor,
        playerVariant: nativeSmokePlayerVariant,
        compression: 'default',
        includeDebugSymbols: true,
        excludeUnusedAssets: true,
        includeShaderSources: false,
        localization: { locales: ['en'], defaultLocale: 'en', quality: 'release' },
        assetMemory: { kind: 'builtin', preset: 'balanced' },
        desktop: { artifact: 'appimage', executableName: 'tea-game' },
      },
      templateToken: `${installed.entry!.templateId}/${installed.entry!.buildId}`,
      outputDirectory,
      packagePath: linuxRuntimePackage!,
      iconSourcePath,
      runtimePackageEvidence: {
        sourceFingerprint: 'fnv1a:12345678',
        packageSha256: sha256(fs.readFileSync(linuxRuntimePackage!)),
      },
      identity: {
        displayName: 'Tea Game 茶',
        applicationId: 'com.noveltea.linux-smoke',
        saveNamespace,
        versionName: '1.0.0',
        defaultLocale: 'en-US',
      },
      display: {
        aspectRatio: { width: 16, height: 9 },
        orientation: 'landscape',
        barColor: '#000000',
      },
      runtimeDisplay: {
        referenceResolution: { width: 1920, height: 1080 },
        worldRasterPolicy: 'capped',
        barColor: '#000000',
      },
      accessibility: {
        uiScale: { enabled: true, minimum: 1, maximum: 2 },
        textScale: { enabled: true, minimum: 1, maximum: 2 },
      },
      playerRuntimeApiVersion: 1,
      linuxAppImageTool,
    });
    expect(result.success, result.diagnostics.map((item) => item.message).join('\n')).toBe(true);
    expect(result.archivePath && fs.existsSync(result.archivePath)).toBe(true);
    expect(result.symbolArchivePath && fs.existsSync(result.symbolArchivePath)).toBe(true);
    const appImagePath = `${outputDirectory}.AppImage`;
    expect(fs.existsSync(appImagePath)).toBe(true);

    const desktop = fs.readFileSync(
      path.join(outputDirectory, 'share/applications/com.noveltea.linux-smoke.desktop'),
      'utf8',
    );
    expect(desktop).toContain('X-NovelTea-ApplicationId=com.noveltea.linux-smoke');
    expect(desktop).toContain(`X-NovelTea-SaveNamespace=${saveNamespace}`);

    const unrelatedWorkingDirectory = fs.mkdtempSync(
      path.join(os.tmpdir(), 'NovelTea unrelated cwd '),
    );
    const xdgDataHome = path.join(root, 'xdg data');
    const home = path.join(root, 'home');
    fs.mkdirSync(home, { recursive: true });
    roots.push(unrelatedWorkingDirectory);
    const child = spawn(path.join(outputDirectory, 'tea-game'), [], {
      cwd: unrelatedWorkingDirectory,
      detached: true,
      env: { ...process.env, HOME: home, XDG_DATA_HOME: xdgDataHome },
      stdio: ['ignore', 'ignore', 'pipe'],
    });
    let stderr = '';
    child.stderr?.on('data', (chunk) => {
      stderr += chunk.toString();
    });
    try {
      const deadline = Date.now() + 20_000;
      while (Date.now() < deadline) {
        if (stderr.includes('[engine] entering main loop')) break;
        if (child.exitCode !== null) break;
        await new Promise((resolve) => setTimeout(resolve, 250));
      }
      expect(stderr, `exit=${child.exitCode}`).toContain('[engine] entering main loop');
      expect(stderr).toContain('[engine] loaded compiled project: project:/game.ntpkg');
      expect(stderr).not.toContain('asset not found while reading system:/');
      expect(stderr).not.toContain('Engine initialization failed');
      expect(child.exitCode).toBeNull();
    } finally {
      await terminateLinuxProcessGroup(child);
    }

    const appImageChild = spawn(appImagePath, [], {
      cwd: unrelatedWorkingDirectory,
      detached: true,
      env: {
        ...process.env,
        APPIMAGE_EXTRACT_AND_RUN: '1',
        HOME: home,
        XDG_DATA_HOME: xdgDataHome,
      },
      stdio: ['ignore', 'ignore', 'pipe'],
    });
    let appImageStderr = '';
    appImageChild.stderr?.on('data', (chunk) => {
      appImageStderr += chunk.toString();
    });
    try {
      const deadline = Date.now() + 20_000;
      while (Date.now() < deadline) {
        if (appImageStderr.includes('[engine] entering main loop')) break;
        if (appImageChild.exitCode !== null) break;
        await new Promise((resolve) => setTimeout(resolve, 250));
      }
      expect(appImageStderr, `exit=${appImageChild.exitCode}`).toContain(
        '[engine] entering main loop',
      );
      expect(appImageStderr).toContain('[engine] loaded compiled project: project:/game.ntpkg');
      expect(appImageStderr).not.toContain('asset not found while reading system:/');
      expect(appImageStderr).not.toContain('Engine initialization failed');
      expect(appImageChild.exitCode).toBeNull();
    } finally {
      await terminateLinuxProcessGroup(appImageChild);
    }
    const wayland = process.env.SDL_VIDEODRIVER === 'wayland';
    writeNativeSmokeEvidence(
      'linux',
      wayland
        ? ['linux-wayland-launch']
        : [
            'linux-native-launch',
            'linux-x11-launch',
            'linux-desktop-integration',
            'linux-appimage-launch',
          ],
      wayland
        ? 'Finalized Linux export launched successfully through Wayland.'
        : 'Finalized Linux directory and AppImage exports launched through X11 and desktop integration metadata was verified.',
    );
  }, 60_000);
});

describe.runIf(process.platform === 'darwin' && !!macosTemplateArchive && !!macosRuntimePackage)(
  'macOS app bundle native smoke',
  () => {
    it('launches the real unsigned app bundle and verifies metadata and dependency closure', async () => {
      const root = fs.mkdtempSync(path.join(os.tmpdir(), 'NovelTea macOS export 茶 '));
      roots.push(root);
      configureTemplateRegistryRoot(path.join(root, 'template registry'));
      const installed = await installPlayerTemplate({
        archivePath: macosTemplateArchive!,
        origin: 'release-ci-smoke',
      });
      expect(installed.success, installed.diagnostics.map((item) => item.message).join('\n')).toBe(
        true,
      );
      const iconSourcePath = path.join(root, 'icon.png');
      await sharp({ create: { width: 1024, height: 1024, channels: 4, background: '#553399' } })
        .png()
        .toFile(iconSourcePath);
      const outputDirectory = path.join(root, 'Tea Game 茶.app');
      const result = await stagePlatformExport({
        operationId: 'macos-native-smoke',
        profile: {
          format: PLATFORM_EXPORT_PROFILE_FORMAT,
          id: 'macos-native-smoke',
          label: 'macOS native smoke',
          target: 'macos',
          architecture: 'arm64',
          packageAccess: 'bundle-resource',
          buildFlavor: nativeSmokeBuildFlavor,
          playerVariant: nativeSmokePlayerVariant,
          compression: 'default',
          includeDebugSymbols: true,
          excludeUnusedAssets: true,
          includeShaderSources: false,
          localization: { locales: ['en'], defaultLocale: 'en', quality: 'release' },
          assetMemory: { kind: 'builtin', preset: 'balanced' },
          desktop: { artifact: 'app-bundle', executableName: 'TeaGame' },
        },
        templateToken: `${installed.entry!.templateId}/${installed.entry!.buildId}`,
        outputDirectory,
        packagePath: macosRuntimePackage!,
        iconSourcePath,
        runtimePackageEvidence: {
          sourceFingerprint: 'fnv1a:12345678',
          packageSha256: sha256(fs.readFileSync(macosRuntimePackage!)),
        },
        identity: {
          displayName: 'Tea Game 茶',
          shortName: 'Tea Game',
          applicationId: 'com.noveltea.macos-smoke',
          saveNamespace: `com.noveltea.macos-smoke-${Date.now()}`,
          versionName: '1.0.0',
          defaultLocale: 'en-US',
        },
        display: {
          aspectRatio: { width: 16, height: 9 },
          orientation: 'landscape',
          barColor: '#000000',
        },
        runtimeDisplay: {
          referenceResolution: { width: 1920, height: 1080 },
          worldRasterPolicy: 'capped',
          barColor: '#000000',
        },
        accessibility: {
          uiScale: { enabled: true, minimum: 1, maximum: 2 },
          textScale: { enabled: true, minimum: 1, maximum: 2 },
        },
        capabilities: ['network.client'],
        playerRuntimeApiVersion: 1,
        macosDmg: { command: 'hdiutil', args: ['create', '-volname', 'Tea Game', '-srcfolder'] },
      });
      expect(result.success, result.diagnostics.map((item) => item.message).join('\n')).toBe(true);
      expect(result.archivePath && fs.existsSync(result.archivePath)).toBe(true);
      expect(result.symbolArchivePath && fs.existsSync(result.symbolArchivePath)).toBe(true);
      expect(
        result.artifacts?.some(
          (artifact) => artifact.kind === 'dmg' && fs.existsSync(artifact.path),
        ),
      ).toBe(true);
      const executable = path.join(outputDirectory, 'Contents/MacOS/TeaGame');
      const plist = path.join(outputDirectory, 'Contents/Info.plist');
      expect(spawnSync('plutil', ['-lint', plist]).status).toBe(0);
      const dependencies = spawnSync('otool', ['-L', executable], { encoding: 'utf8' });
      expect(dependencies.status, dependencies.stderr).toBe(0);
      const dependencyInstallNames = dependencies.stdout.split(/\r?\n/).slice(1).join('\n');
      expect(dependencyInstallNames).not.toMatch(/\/Users\/|\/tmp\/|\/build\//);
      const launch = spawnSync('open', ['-n', outputDirectory], { encoding: 'utf8' });
      expect(launch.status, launch.stderr).toBe(0);
      let launchedByBundle = false;
      const bundleDeadline = Date.now() + 10_000;
      while (Date.now() < bundleDeadline) {
        const processLookup = spawnSync(
          'pgrep',
          ['-f', `${outputDirectory}/Contents/MacOS/TeaGame`],
          { encoding: 'utf8' },
        );
        if (processLookup.status === 0 && processLookup.stdout.trim()) {
          launchedByBundle = true;
          break;
        }
        await new Promise((resolve) => setTimeout(resolve, 250));
      }
      expect(launchedByBundle).toBe(true);
      spawnSync('pkill', ['-f', `${outputDirectory}/Contents/MacOS/TeaGame`]);
      const child = spawn(executable, [], {
        cwd: os.tmpdir(),
        stdio: ['ignore', 'ignore', 'pipe'],
      });
      let stderr = '';
      child.stderr?.on('data', (chunk) => {
        stderr += chunk.toString();
      });
      try {
        const deadline = Date.now() + 20_000;
        while (
          Date.now() < deadline &&
          !stderr.includes('[engine] entering main loop') &&
          child.exitCode === null
        )
          await new Promise((resolve) => setTimeout(resolve, 250));
        expect(stderr, `exit=${child.exitCode}`).toContain('[engine] entering main loop');
        expect(stderr).toContain('[engine] loaded compiled project: project:/game.ntpkg');
        expect(stderr).not.toContain('Engine initialization failed');
      } finally {
        if (child.exitCode === null) child.kill();
      }
      writeNativeSmokeEvidence(
        'macos',
        ['macos-native-launch', 'macos-launchservices-launch'],
        'Finalized unsigned macOS app bundle launched both through LaunchServices and by its contained executable.',
      );
    }, 120_000);
  },
);
