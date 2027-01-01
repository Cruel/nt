import { describe, expect, it } from 'vite-plus/test';
import {
  evaluateTemplateCompatibility,
  spatialRequiredFeatures,
} from '../../shared/project-schema/template-compatibility';
import {
  parsePlatformExportProfile,
  parseTemplateDescriptor,
  type TemplateCompatibilityRequirements,
} from '../../shared/project-schema/platform-export-contracts';

const sha = 'a'.repeat(64);
const descriptor = parseTemplateDescriptor({
  format: 'noveltea.player-template',
  formatVersion: 1,
  templateId: 'linux-x64-release',
  buildId: 'one',
  engineVersion: '1',
  platform: 'linux',
  architecture: 'x64',
  minimumPlatformVersion: 'glibc 2.28',
  graphicsBackends: ['opengl'],
  shaderVariants: ['glsl-330'],
  compiledProjectFormatVersion: 1,
  playerRuntimeApiVersion: 1,
  compiledFeatures: ['lua'],
  capabilities: ['gamepad'],
  buildFlavor: 'release',
  playerVariant: 'standard',
  packageAccessModes: ['sidecar'],
  files: [{ path: 'bin/player', size: 1, mode: 493, sha256: sha }],
  runtimeDependencies: [{ path: 'bin/player', kind: 'library' }],
  artifacts: {
    archive: 'player.tar.gz',
    symbols: 'symbols.tar.gz',
    sbom: 'SBOM.cdx.json',
    notices: 'licenses/index.json',
  },
  provenance: { provider: 'local', source: 'test' },
  host: { assembly: 'any', requiresToolchain: false, tools: [] },
});
const profile = parsePlatformExportProfile({
  format: 'noveltea.platform-export-profile',
  id: 'linux',
  label: 'Linux',
  target: 'linux',
  architecture: 'x64',
  buildFlavor: 'release',
  packageAccess: 'sidecar',
  desktop: { artifact: 'tar', executableName: 'game' },
});

describe('template compatibility', () => {
  it('requires VRM only for referenced humanoid model resources', () => {
    const assets = {
      avatar: { modelVrm: { hasBoneTracks: false } },
      animated: { modelVrm: { hasBoneTracks: true } },
    };
    expect(spatialRequiredFeatures([], [], assets)).toEqual([]);
    expect(
      spatialRequiredFeatures([], [{ nodes: [{ model: { asset: { id: 'avatar' } } }] }], assets),
    ).toEqual(['model-3d', 'model-3d-vrm', 'spatial-3d']);
    expect(
      spatialRequiredFeatures([], [{ nodes: [{ model: { asset: { id: 'animated' } } }] }], assets),
    ).toEqual(['model-3d', 'model-3d-ozz', 'model-3d-vrm', 'spatial-3d']);
  });
  it('accepts a complete match', () =>
    expect(
      evaluateTemplateCompatibility(descriptor, {
        profile,
        compiledProjectFormatVersion: 1,
        playerRuntimeApiVersion: 1,
        shaderVariants: ['glsl-330'],
        graphicsBackends: ['opengl'],
        capabilities: ['gamepad'],
        requiredFeatures: ['lua'],
      }).compatible,
    ).toBe(true));
  it('requires spatial support for 3D attachments in a Composition', () => {
    const requiredFeatures = spatialRequiredFeatures(
      [],
      [{ nodes: [{ children: [{ mesh: { primitive: 'box' } }] }] }],
    );
    const requirements: TemplateCompatibilityRequirements = {
      profile,
      compiledProjectFormatVersion: 1,
      playerRuntimeApiVersion: 1,
      shaderVariants: ['glsl-330'],
      graphicsBackends: [],
      capabilities: [],
      requiredFeatures,
    };
    const rejected = evaluateTemplateCompatibility(descriptor, requirements);
    expect(rejected.diagnostics.map(({ code }) => code)).toEqual(['template-feature-mismatch']);
    const compatible = evaluateTemplateCompatibility(
      { ...descriptor, compiledFeatures: [...descriptor.compiledFeatures, 'spatial-3d'] },
      requirements,
    );
    expect(compatible.compatible).toBe(true);
  });

  it('keeps Canvas Colliders free of 3D support alongside a World control', () => {
    const collider = (kind: string) => ({
      transform: { billboard: 'none' },
      colliders: [{ id: 'body', shape: { kind } }],
    });
    const nodes = ['rectangle', 'circle', 'capsule', 'polygon'].map(collider);
    const canvas = { space: 'canvas-2d', nodes };
    const compositions = [{ nodes: [{ children: nodes }] }];
    expect(spatialRequiredFeatures([canvas], compositions)).toEqual([]);
    const world = { space: 'world-3d', nodes: [collider('box')] };
    expect(spatialRequiredFeatures([canvas, world], compositions)).toEqual(['spatial-3d']);
  });
  it('distinguishes reachable Model attachments from primitive 3D support', () => {
    const world = { space: 'world-3d', nodes: [{ mesh: { primitive: 'box' } }] };
    expect(spatialRequiredFeatures([world], [])).toEqual(['spatial-3d']);
    expect(spatialRequiredFeatures([{ space: 'canvas-2d', nodes: [] }], [])).toEqual([]);
    const requiredFeatures = spatialRequiredFeatures(
      [world],
      [{ nodes: [{ children: [{ model: { asset: 'prop' } }] }] }],
    );
    expect(requiredFeatures).toEqual(['model-3d', 'spatial-3d']);
    const rejected = evaluateTemplateCompatibility(
      { ...descriptor, compiledFeatures: [...descriptor.compiledFeatures, 'spatial-3d'] },
      {
        profile,
        compiledProjectFormatVersion: 1,
        playerRuntimeApiVersion: 1,
        shaderVariants: ['glsl-330'],
        graphicsBackends: [],
        capabilities: [],
        requiredFeatures,
      },
    );
    expect(rejected.diagnostics.map(({ code }) => code)).toEqual(['template-feature-mismatch']);
    const animatedFeatures = spatialRequiredFeatures(
      [world],
      [
        {
          nodes: [
            { model: { asset: 'static-prop', ozzClipCount: 0 } },
            { children: [{ model: { asset: 'door', ozzClipCount: 2 } }] },
          ],
        },
      ],
    );
    expect(animatedFeatures).toEqual(['model-3d', 'model-3d-ozz', 'spatial-3d']);
    const morphFeatures = spatialRequiredFeatures(
      [world],
      [
        {
          nodes: [
            {
              model: {
                asset: 'face',
                ozzClipCount: 1,
                playbackCatalog: {
                  clips: [{ channels: [], morphChannels: [{ node: 0, target: 0 }] }],
                },
              },
            },
          ],
        },
      ],
    );
    expect(morphFeatures).toEqual(['model-3d', 'spatial-3d']);
    const staticOnlyTemplate = evaluateTemplateCompatibility(
      {
        ...descriptor,
        compiledFeatures: [...descriptor.compiledFeatures, 'spatial-3d', 'model-3d'],
      },
      {
        profile,
        compiledProjectFormatVersion: 1,
        playerRuntimeApiVersion: 1,
        shaderVariants: ['glsl-330'],
        graphicsBackends: [],
        capabilities: [],
        requiredFeatures: animatedFeatures,
      },
    );
    expect(staticOnlyTemplate.diagnostics.map(({ code }) => code)).toEqual([
      'template-feature-mismatch',
    ]);
  });

  it('selects optimized devtools templates independently of release packaging', () => {
    const developerProfile = parsePlatformExportProfile({ ...profile, playerVariant: 'devtools' });
    const standardMismatch = evaluateTemplateCompatibility(descriptor, {
      profile: developerProfile,
      compiledProjectFormatVersion: 1,
      playerRuntimeApiVersion: 1,
      shaderVariants: ['glsl-330'],
      graphicsBackends: ['opengl'],
      capabilities: ['gamepad'],
      requiredFeatures: ['lua'],
    });
    expect(standardMismatch.diagnostics.map((item) => item.code)).toContain(
      'template-variant-mismatch',
    );
    const developerMatch = evaluateTemplateCompatibility(
      { ...descriptor, templateId: 'linux-x64-devtools', playerVariant: 'devtools' },
      {
        profile: developerProfile,
        compiledProjectFormatVersion: 1,
        playerRuntimeApiVersion: 1,
        shaderVariants: ['glsl-330'],
        graphicsBackends: ['opengl'],
        capabilities: ['gamepad'],
        requiredFeatures: ['lua'],
      },
    );
    expect(developerMatch.compatible).toBe(true);
    expect(developerProfile.buildFlavor).toBe('release');
  });
  it('reports each incompatible contract dimension', () => {
    const incompatibleProfile = parsePlatformExportProfile({
      ...profile,
      architecture: 'arm64',
      buildFlavor: 'debug',
      packageAccess: 'bundle-resource',
    });
    const result = evaluateTemplateCompatibility(
      { ...descriptor, compiledProjectFormatVersion: 2, playerRuntimeApiVersion: 2 },
      {
        profile: incompatibleProfile,
        compiledProjectFormatVersion: 1,
        playerRuntimeApiVersion: 1,
        shaderVariants: ['essl-300'],
        graphicsBackends: ['vulkan'],
        capabilities: ['microphone'],
        requiredFeatures: ['rmlui'],
        host: { platform: 'windows', availableTools: [] },
      },
    );
    expect(result.diagnostics.map((item) => item.code)).toEqual(
      expect.arrayContaining([
        'template-architecture-mismatch',
        'template-flavor-mismatch',
        'template-package-access-mismatch',
        'template-compiled-project-format-mismatch',
        'template-player-runtime-api-mismatch',
        'template-shader-variant-mismatch',
        'template-renderer-mismatch',
        'template-capability-mismatch',
        'template-feature-mismatch',
      ]),
    );
  });
  it('checks every Android template contract dimension', () => {
    const androidProfile = parsePlatformExportProfile({
      format: 'noveltea.platform-export-profile',
      id: 'android',
      label: 'Android',
      target: 'android',
      architecture: 'arm64',
      buildFlavor: 'release',
      packageAccess: 'android-private-copy',
      android: { artifact: 'both', abi: 'arm64-v8a', minSdk: 24 },
    });
    const androidDescriptor = parseTemplateDescriptor({
      ...descriptor,
      templateId: 'android',
      platform: 'android',
      architecture: 'arm64',
      abi: 'arm64-v8a',
      minimumPlatformVersion: '24',
      packageAccessModes: ['android-private-copy'],
      android: {
        gradleProjectRoot: 'gradle',
        applicationModule: 'app',
        gradleWrapperPath: 'gradle/gradlew',
        bundletoolPath: 'gradle/tools/bundletool.jar',
        insertionRoots: {
          generatedSource: 'app/generated',
          resources: 'app/res',
          assets: 'app/assets',
        },
        namespace: 'org.noveltea.player',
        activityClass: 'org.noveltea.player.MainActivity',
        nativeLibraryName: 'noveltea-player',
        supportedAbis: ['x86_64'],
        artifactKinds: ['apk'],
        packageAccessModes: ['android-asset'],
        minimumSdk: { minimum: 26, maximum: 35 },
        targetSdk: 35,
        compileSdk: 35,
        toolchain: {
          gradle: '8.10',
          androidGradlePlugin: '8.5.1',
          java: '17',
          buildTools: '35.0.0',
          ndk: '28.0',
          cmake: '3.31',
          bundletool: '1.18',
        },
        roles: {
          manifest: ['app/AndroidManifest.xml'],
          nativeLibraries: [],
          runtimeAssets: [],
          notices: [],
          supportFiles: ['gradle/gradlew'],
        },
      },
    });
    const result = evaluateTemplateCompatibility(androidDescriptor, {
      profile: androidProfile,
      compiledProjectFormatVersion: 1,
      playerRuntimeApiVersion: 1,
      shaderVariants: [],
      graphicsBackends: [],
      capabilities: [],
      requiredFeatures: [],
    });
    expect(result.diagnostics.map((item) => item.code)).toEqual(
      expect.arrayContaining([
        'template-android-abi-mismatch',
        'template-android-artifact-mismatch',
        'template-android-package-access-mismatch',
        'template-android-sdk-mismatch',
      ]),
    );
  });
});
