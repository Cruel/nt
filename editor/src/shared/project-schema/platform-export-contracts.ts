import { z } from 'zod';
import { nativeCheck, nativeOperation } from './native-schema-operations';
import { exportLocalizationPolicySchema } from './authoring-export';
import { COMPILED_PROJECT_FORMAT_VERSION } from './compiled-project';
import {
  preparedRuntimeArtifactSchema,
  type PreparedRuntimeArtifact,
} from './prepared-runtime-artifact';
import type { ProjectValidationDiagnostic } from './project-diagnostic-projection';
import { MAX_REFERENCE_RESOLUTION_DIMENSION } from './project-display-contract';

export const PLAYER_CONFIG_FORMAT = 'noveltea.player-config' as const;
export const PLAYER_RUNTIME_API_VERSION = 1 as const;
export const TEMPLATE_DESCRIPTOR_FORMAT = 'noveltea.player-template' as const;
export const TEMPLATE_DESCRIPTOR_FORMAT_VERSION = 1 as const;
export const PLATFORM_EXPORT_PROFILE_FORMAT = 'noveltea.platform-export-profile' as const;
export const EDITOR_EXPORT_LOCAL_STATE_FORMAT = 'noveltea.editor-export-local-state' as const;
export const PLATFORM_EXPORT_MANIFEST_FORMAT = 'noveltea.platform-export-manifest' as const;
export const TEMPLATE_REGISTRY_FORMAT = 'noveltea.template-registry' as const;
export const TEMPLATE_REGISTRY_INDEX_FORMAT = 'noveltea.template-registry-index' as const;

const trimmedNonEmptyStringSchema = z
  .string()
  .check(nativeCheck('string.trim', z.trim()), z.minLength(1));
export const signingSecretReferenceSchema = z
  .string()
  .check(
    nativeCheck('string.trim', z.trim()),
    z.regex(/^env:[A-Za-z_][A-Za-z0-9_]*$/, 'Signing secrets must use env:NAME references.'),
  );

export const exportCapabilityValues = [
  'network.client',
  'external-url',
  'clipboard.read',
  'clipboard.write',
  'gamepad',
  'vibration',
  'microphone',
  'notifications',
  'custom-url-scheme',
  'billing',
] as const;
export const exportPlatformValues = ['windows', 'linux', 'macos', 'web', 'android'] as const;
export const exportBuildFlavorValues = ['debug', 'release'] as const;
export const playerTemplateVariantValues = ['standard', 'devtools'] as const;
export const exportArchitectureValues = ['x64', 'arm64', 'wasm32', 'x86_64'] as const;

export type ExportCapability = (typeof exportCapabilityValues)[number];
export type ExportPlatform = (typeof exportPlatformValues)[number];

export const assetMemoryBuiltinPresetValues = ['low', 'balanced', 'high'] as const;
export const assetMemoryPresetValues = [...assetMemoryBuiltinPresetValues, 'custom'] as const;
const minimumTemporaryAssetBudgetBytes = 1024 * 1024;
const positiveRuntimeByteCountSchema = z.number().int().positive().max(Number.MAX_SAFE_INTEGER);
const nonNegativeRuntimeByteCountSchema = z.number().int().min(0).max(Number.MAX_SAFE_INTEGER);

export const assetMemoryPolicyOverridesSchema = z
  .object({
    preparedCpuBytes: positiveRuntimeByteCountSchema.optional(),
    gpuBytes: positiveRuntimeByteCountSchema.optional(),
    audioBytes: positiveRuntimeByteCountSchema.optional(),
    temporaryBytes: positiveRuntimeByteCountSchema.min(minimumTemporaryAssetBudgetBytes).optional(),
    warmPreparedCpuBytes: nonNegativeRuntimeByteCountSchema.optional(),
    warmGpuBytes: nonNegativeRuntimeByteCountSchema.optional(),
    warmAudioBytes: nonNegativeRuntimeByteCountSchema.optional(),
  })
  .strict();

export const customAssetMemoryPolicySchema = assetMemoryPolicyOverridesSchema;

export const assetMemoryPolicyDefinitionSchema = z
  .object({
    id: trimmedNonEmptyStringSchema,
    label: trimmedNonEmptyStringSchema,
    basePreset: z.enum(assetMemoryBuiltinPresetValues),
    overrides: assetMemoryPolicyOverridesSchema.default({}),
  })
  .strict();

export const assetMemoryProfileSchema = z.discriminatedUnion('kind', [
  z
    .object({
      kind: z.literal('builtin'),
      preset: z.enum(assetMemoryBuiltinPresetValues),
    })
    .strict(),
  z
    .object({
      kind: z.literal('policy'),
      policyId: trimmedNonEmptyStringSchema,
    })
    .strict(),
]);

export const resolvedAssetMemoryPolicySchema = z
  .object({
    preset: z.enum(assetMemoryPresetValues),
    preparedCpuBytes: positiveRuntimeByteCountSchema,
    gpuBytes: positiveRuntimeByteCountSchema,
    audioBytes: positiveRuntimeByteCountSchema,
    temporaryBytes: positiveRuntimeByteCountSchema.min(minimumTemporaryAssetBudgetBytes),
    warmPreparedCpuBytes: nonNegativeRuntimeByteCountSchema,
    warmGpuBytes: nonNegativeRuntimeByteCountSchema,
    warmAudioBytes: nonNegativeRuntimeByteCountSchema,
  })
  .strict()
  .superRefine((value, context) => {
    const pairs = [
      ['warmPreparedCpuBytes', 'preparedCpuBytes', 'Warm prepared CPU'],
      ['warmGpuBytes', 'gpuBytes', 'Warm GPU'],
      ['warmAudioBytes', 'audioBytes', 'Warm audio'],
    ] as const;
    for (const [warmField, totalField, label] of pairs) {
      if (value[warmField] <= value[totalField]) continue;
      context.addIssue({
        code: 'custom',
        path: [warmField],
        message: `${label} ceiling must not exceed its total residency ceiling.`,
      });
    }
  });

export type AssetMemoryProfile = z.infer<typeof assetMemoryProfileSchema>;
export type AssetMemoryPolicyDefinition = z.infer<typeof assetMemoryPolicyDefinitionSchema>;
export type AssetMemoryBuiltinPreset = (typeof assetMemoryBuiltinPresetValues)[number];
export type ResolvedAssetMemoryPolicy = z.infer<typeof resolvedAssetMemoryPolicySchema>;

const mib = (value: number) => value * 1024 * 1024;
// Used only by the legacy authoring-load migration below. Canonical policy resolution never derives
// Warm capacity from a percentage.
const legacyPercentageBytes = (totalBytes: number, percent: number) =>
  Math.floor(totalBytes / 100) * percent + Math.floor(((totalBytes % 100) * percent) / 100);
type MeasuredAssetMemoryDefault = Omit<ResolvedAssetMemoryPolicy, 'preset'>;
type AssetMemoryTargetFamily = 'desktop' | 'android' | 'web';
type AssetMemoryMeasuredPreset = 'low' | 'balanced' | 'high';

const measuredAssetMemoryDefaults: Record<
  AssetMemoryTargetFamily,
  Record<AssetMemoryMeasuredPreset, MeasuredAssetMemoryDefault>
> = {
  desktop: {
    low: {
      preparedCpuBytes: mib(64),
      gpuBytes: mib(640),
      audioBytes: mib(32),
      temporaryBytes: mib(32),
      warmPreparedCpuBytes: 13_421_772,
      warmGpuBytes: mib(512),
      warmAudioBytes: 6_710_886,
    },
    balanced: {
      preparedCpuBytes: mib(128),
      gpuBytes: mib(1280),
      audioBytes: mib(64),
      temporaryBytes: mib(64),
      warmPreparedCpuBytes: 40_265_318,
      warmGpuBytes: mib(1024),
      warmAudioBytes: 20_132_659,
    },
    high: {
      preparedCpuBytes: mib(256),
      gpuBytes: mib(2560),
      audioBytes: mib(128),
      temporaryBytes: mib(128),
      warmPreparedCpuBytes: 107_374_182,
      warmGpuBytes: mib(2048),
      warmAudioBytes: 53_687_091,
    },
  },
  android: {
    low: {
      preparedCpuBytes: mib(48),
      gpuBytes: mib(352),
      audioBytes: mib(24),
      temporaryBytes: mib(24),
      warmPreparedCpuBytes: 7_549_747,
      warmGpuBytes: mib(256),
      warmAudioBytes: 3_774_873,
    },
    balanced: {
      preparedCpuBytes: mib(96),
      gpuBytes: mib(704),
      audioBytes: mib(48),
      temporaryBytes: mib(48),
      warmPreparedCpuBytes: 25_165_824,
      warmGpuBytes: mib(512),
      warmAudioBytes: 12_582_912,
    },
    high: {
      preparedCpuBytes: mib(192),
      gpuBytes: mib(1408),
      audioBytes: mib(96),
      temporaryBytes: mib(96),
      warmPreparedCpuBytes: 70_464_307,
      warmGpuBytes: mib(1024),
      warmAudioBytes: 35_232_153,
    },
  },
  web: {
    low: {
      preparedCpuBytes: mib(32),
      gpuBytes: mib(320),
      audioBytes: mib(16),
      temporaryBytes: mib(16),
      warmPreparedCpuBytes: 3_355_443,
      warmGpuBytes: mib(256),
      warmAudioBytes: 1_677_721,
    },
    balanced: {
      preparedCpuBytes: mib(64),
      gpuBytes: mib(640),
      audioBytes: mib(32),
      temporaryBytes: mib(32),
      warmPreparedCpuBytes: 13_421_772,
      warmGpuBytes: mib(512),
      warmAudioBytes: 6_710_886,
    },
    high: {
      preparedCpuBytes: mib(128),
      gpuBytes: mib(1280),
      audioBytes: mib(64),
      temporaryBytes: mib(64),
      warmPreparedCpuBytes: 40_265_318,
      warmGpuBytes: mib(1024),
      warmAudioBytes: 20_132_659,
    },
  },
};

// Legacy percentage-authored policies used these pre-recalibration GPU denominators when no GPU
// total override was present. Keep them isolated to the load migration so existing projects retain
// their effective Warm capacity after the canonical contract switches to bytes.
const legacyPercentageGpuBytes: Record<
  AssetMemoryTargetFamily,
  Record<AssetMemoryMeasuredPreset, number>
> = {
  desktop: { low: mib(128), balanced: mib(256), high: mib(512) },
  android: { low: mib(96), balanced: mib(192), high: mib(384) },
  web: { low: mib(64), balanced: mib(128), high: mib(256) },
};

export function resolveAssetMemoryPolicy(
  target: ExportPlatform,
  profile: AssetMemoryProfile,
  policies: readonly AssetMemoryPolicyDefinition[] = [],
): ResolvedAssetMemoryPolicy {
  const family = target === 'web' ? 'web' : target === 'android' ? 'android' : 'desktop';
  const policy =
    profile.kind === 'policy'
      ? policies.find((candidate) => candidate.id === profile.policyId)
      : undefined;
  if (profile.kind === 'policy' && !policy)
    throw new Error(`Unknown asset memory policy '${profile.policyId}'.`);
  const baselinePreset = profile.kind === 'builtin' ? profile.preset : policy!.basePreset;
  const baseline = measuredAssetMemoryDefaults[family][baselinePreset];
  const overrides = profile.kind === 'policy' ? policy!.overrides : undefined;
  const preparedCpuBytes = overrides?.preparedCpuBytes ?? baseline.preparedCpuBytes;
  const gpuBytes = overrides?.gpuBytes ?? baseline.gpuBytes;
  const audioBytes = overrides?.audioBytes ?? baseline.audioBytes;
  return resolvedAssetMemoryPolicySchema.parse({
    preset: profile.kind === 'builtin' ? profile.preset : 'custom',
    preparedCpuBytes,
    gpuBytes,
    audioBytes,
    temporaryBytes: overrides?.temporaryBytes ?? baseline.temporaryBytes,
    warmPreparedCpuBytes: overrides?.warmPreparedCpuBytes ?? baseline.warmPreparedCpuBytes,
    warmGpuBytes: overrides?.warmGpuBytes ?? baseline.warmGpuBytes,
    warmAudioBytes: overrides?.warmAudioBytes ?? baseline.warmAudioBytes,
  });
}

function isAssetMemoryMigrationRecord(value: unknown): value is Record<string, unknown> {
  return typeof value === 'object' && value !== null && !Array.isArray(value);
}

function migrationTargetFamily(target: unknown): AssetMemoryTargetFamily | null {
  if (target === 'web') return 'web';
  if (target === 'android') return 'android';
  if (target === 'windows' || target === 'linux' || target === 'macos') return 'desktop';
  return null;
}

function legacyWarmOverrides(
  family: AssetMemoryTargetFamily,
  preset: AssetMemoryMeasuredPreset,
  overrides: Record<string, unknown>,
  percent: number,
) {
  const baseline = measuredAssetMemoryDefaults[family][preset];
  const preparedCpuBytes =
    typeof overrides.preparedCpuBytes === 'number'
      ? overrides.preparedCpuBytes
      : baseline.preparedCpuBytes;
  const gpuBytes =
    typeof overrides.gpuBytes === 'number'
      ? overrides.gpuBytes
      : legacyPercentageGpuBytes[family][preset];
  const audioBytes =
    typeof overrides.audioBytes === 'number' ? overrides.audioBytes : baseline.audioBytes;
  return {
    ...overrides,
    warmPreparedCpuBytes:
      typeof overrides.warmPreparedCpuBytes === 'number'
        ? overrides.warmPreparedCpuBytes
        : legacyPercentageBytes(preparedCpuBytes, percent),
    warmGpuBytes:
      typeof overrides.warmGpuBytes === 'number'
        ? overrides.warmGpuBytes
        : legacyPercentageBytes(gpuBytes, percent),
    warmAudioBytes:
      typeof overrides.warmAudioBytes === 'number'
        ? overrides.warmAudioBytes
        : legacyPercentageBytes(audioBytes, percent),
  };
}

/**
 * Converts the pre-#174 percentage authoring contract at the project-load boundary. The canonical
 * schema intentionally does not accept the legacy field, so callers must invoke this before strict
 * project parsing. Policies shared across target families are split only when their inherited totals
 * make the equivalent absolute Warm ceilings differ.
 */
export function migrateLegacyAssetMemoryPolicyPercentages(value: unknown): boolean {
  if (!isAssetMemoryMigrationRecord(value)) return false;
  const policies = value.assetMemoryPolicies;
  const profiles = value.profiles;
  if (!Array.isArray(policies) || !Array.isArray(profiles)) return false;

  const ids = new Set(
    policies
      .filter(isAssetMemoryMigrationRecord)
      .map((policy) => policy.id)
      .filter((id): id is string => typeof id === 'string'),
  );
  const labels = new Set(
    policies
      .filter(isAssetMemoryMigrationRecord)
      .map((policy) => policy.label)
      .filter((label): label is string => typeof label === 'string')
      .map((label) => label.trim().toLowerCase()),
  );
  const originalPolicies = [...policies];
  let migrated = false;

  const uniqueId = (base: string) => {
    let candidate = base;
    let suffix = 2;
    while (ids.has(candidate)) candidate = `${base}-${suffix++}`;
    ids.add(candidate);
    return candidate;
  };
  const uniqueLabel = (base: string) => {
    let candidate = base;
    let suffix = 2;
    while (labels.has(candidate.trim().toLowerCase())) candidate = `${base} (${suffix++})`;
    labels.add(candidate.trim().toLowerCase());
    return candidate;
  };

  for (const policyValue of originalPolicies) {
    if (!isAssetMemoryMigrationRecord(policyValue)) continue;
    const overridesValue = policyValue.overrides;
    if (!isAssetMemoryMigrationRecord(overridesValue)) continue;
    const percent = overridesValue.prefetchAllowancePercent;
    const preset = policyValue.basePreset;
    if (
      typeof percent !== 'number' ||
      !Number.isInteger(percent) ||
      percent < 0 ||
      percent > 100 ||
      (preset !== 'low' && preset !== 'balanced' && preset !== 'high') ||
      typeof policyValue.id !== 'string' ||
      typeof policyValue.label !== 'string'
    )
      continue;

    const referencedFamilies = new Set<AssetMemoryTargetFamily>();
    for (const profile of profiles) {
      if (!isAssetMemoryMigrationRecord(profile)) continue;
      const assetMemory = profile.assetMemory;
      if (
        !isAssetMemoryMigrationRecord(assetMemory) ||
        assetMemory.kind !== 'policy' ||
        assetMemory.policyId !== policyValue.id
      )
        continue;
      const family = migrationTargetFamily(profile.target);
      if (family) referencedFamilies.add(family);
    }
    if (referencedFamilies.size === 0) referencedFamilies.add('desktop');

    const families = (['desktop', 'android', 'web'] as const).filter((family) =>
      referencedFamilies.has(family),
    );
    const policyIdByFamily = new Map<AssetMemoryTargetFamily, string>();
    let firstOverrides: Record<string, unknown> | null = null;
    let firstFamily: AssetMemoryTargetFamily | null = null;

    for (const family of families) {
      const canonicalOverrides: Record<string, unknown> = legacyWarmOverrides(
        family,
        preset,
        overridesValue,
        percent,
      );
      delete canonicalOverrides.prefetchAllowancePercent;
      if (firstOverrides === null) {
        firstOverrides = canonicalOverrides;
        firstFamily = family;
        policyValue.overrides = canonicalOverrides;
        policyIdByFamily.set(family, policyValue.id);
        continue;
      }
      if (JSON.stringify(canonicalOverrides) === JSON.stringify(firstOverrides)) {
        policyIdByFamily.set(family, policyValue.id);
        continue;
      }
      const familyLabel =
        family === 'desktop' ? 'Desktop' : family === 'android' ? 'Android' : 'Web';
      const cloneId = uniqueId(`${policyValue.id}-${family}-warm`);
      const clone = {
        ...policyValue,
        id: cloneId,
        label: uniqueLabel(`${policyValue.label} (${familyLabel})`),
        overrides: canonicalOverrides,
      };
      policies.push(clone);
      policyIdByFamily.set(family, cloneId);
    }

    if (firstFamily) {
      for (const profile of profiles) {
        if (!isAssetMemoryMigrationRecord(profile)) continue;
        const assetMemory = profile.assetMemory;
        if (
          !isAssetMemoryMigrationRecord(assetMemory) ||
          assetMemory.kind !== 'policy' ||
          assetMemory.policyId !== policyValue.id
        )
          continue;
        const family = migrationTargetFamily(profile.target);
        const migratedId = family ? policyIdByFamily.get(family) : undefined;
        if (migratedId) assetMemory.policyId = migratedId;
      }
    }
    migrated = true;
  }
  return migrated;
}

const relativeArtifactPathSchema = z
  .string()
  .min(1)
  .refine((path) => {
    if (/^(?:[a-zA-Z]:[\\/]|[\\/])/.test(path) || path.includes('\\')) return false;
    return path.split('/').every((part) => part !== '' && part !== '.' && part !== '..');
  }, 'Path must be a normalized relative path without traversal.');

const capabilityArraySchema = z
  .array(z.enum(exportCapabilityValues))
  .transform((values) => [...new Set(values)].sort((a, b) => a.localeCompare(b)));

export const normalizedPlatformDisplayMetadataSchema = z
  .object({
    aspectRatio: z
      .object({ width: z.number().int().positive(), height: z.number().int().positive() })
      .strict(),
    orientation: z.enum(['landscape', 'portrait']),
    barColor: z.string().regex(/^#[0-9a-fA-F]{6}$/),
  })
  .strict();

export const playerDisplayMetadataSchema = z
  .object({
    referenceResolution: z
      .object({
        width: z.number().int().positive().max(MAX_REFERENCE_RESOLUTION_DIMENSION),
        height: z.number().int().positive().max(MAX_REFERENCE_RESOLUTION_DIMENSION),
      })
      .strict(),
    worldRasterPolicy: z.enum(['capped', 'native']),
    barColor: z.string().regex(/^#[0-9a-fA-F]{6}$/),
  })
  .strict();

const accessibilityScalePolicySchema = z
  .object({
    enabled: z.boolean(),
    minimum: z.number().finite().positive(),
    maximum: z.number().finite().positive(),
  })
  .strict()
  .superRefine((policy, context) => {
    if (policy.minimum > policy.maximum)
      context.addIssue({ code: 'custom', message: 'Minimum scale must not exceed maximum.' });
    if (policy.enabled && (policy.minimum > 1 || policy.maximum < 1))
      context.addIssue({ code: 'custom', message: 'Enabled scale range must include 1.0.' });
  });

export const playerAccessibilityMetadataSchema = z
  .object({
    uiScale: accessibilityScalePolicySchema,
    textScale: accessibilityScalePolicySchema,
  })
  .strict();

const androidArtifactKindSchema = z.enum(['apk', 'aab', 'both']);
const androidAbiSchema = z.enum(['arm64-v8a', 'x86_64']);
const androidPackageAccessSchema = z.enum(['android-asset', 'android-private-copy']);

const androidTemplateDescriptorSchema = z
  .object({
    gradleProjectRoot: relativeArtifactPathSchema,
    applicationModule: trimmedNonEmptyStringSchema,
    gradleWrapperPath: relativeArtifactPathSchema,
    bundletoolPath: relativeArtifactPathSchema,
    insertionRoots: z
      .object({
        generatedSource: relativeArtifactPathSchema,
        resources: relativeArtifactPathSchema,
        assets: relativeArtifactPathSchema,
      })
      .strict(),
    namespace: trimmedNonEmptyStringSchema,
    activityClass: trimmedNonEmptyStringSchema,
    nativeLibraryName: trimmedNonEmptyStringSchema,
    supportedAbis: z.array(androidAbiSchema).min(1),
    artifactKinds: z.array(z.enum(['apk', 'aab'])).min(1),
    packageAccessModes: z.array(androidPackageAccessSchema).min(1),
    minimumSdk: z
      .object({ minimum: z.number().int().positive(), maximum: z.number().int().positive() })
      .strict()
      .refine(({ minimum, maximum }) => minimum <= maximum, 'Minimum SDK range is inverted.'),
    targetSdk: z.number().int().positive(),
    compileSdk: z.number().int().positive(),
    toolchain: z
      .object({
        gradle: z.string().min(1),
        androidGradlePlugin: z.string().min(1),
        java: z.string().min(1),
        buildTools: z.string().min(1),
        ndk: z.string().min(1),
        cmake: z.string().min(1),
        bundletool: z.string().min(1),
      })
      .strict(),
    roles: z
      .object({
        manifest: z.array(relativeArtifactPathSchema),
        nativeLibraries: z.array(relativeArtifactPathSchema),
        runtimeAssets: z.array(relativeArtifactPathSchema),
        notices: z.array(relativeArtifactPathSchema),
        supportFiles: z.array(relativeArtifactPathSchema),
      })
      .strict(),
  })
  .strict();

export const playerBootstrapConfigSchema = z
  .object({
    format: z.literal(PLAYER_CONFIG_FORMAT),
    formatVersion: z.literal(PLAYER_RUNTIME_API_VERSION),
    displayName: trimmedNonEmptyStringSchema,
    applicationId: trimmedNonEmptyStringSchema,
    saveNamespace: trimmedNonEmptyStringSchema,
    versionName: trimmedNonEmptyStringSchema,
    defaultLocale: trimmedNonEmptyStringSchema.optional(),
    package: z
      .object({
        path: relativeArtifactPathSchema,
        sha256: z
          .string()
          .regex(/^[0-9a-f]{64}$/, 'SHA-256 must contain 64 lowercase hexadecimal characters.'),
      })
      .strict(),
    capabilities: capabilityArraySchema,
    display: playerDisplayMetadataSchema,
    accessibility: playerAccessibilityMetadataSchema,
    assetMemory: resolvedAssetMemoryPolicySchema.optional(),
  })
  .strict();

export const templateDescriptorSchema = z
  .object({
    format: z.literal(TEMPLATE_DESCRIPTOR_FORMAT),
    formatVersion: z.literal(TEMPLATE_DESCRIPTOR_FORMAT_VERSION),
    templateId: trimmedNonEmptyStringSchema,
    buildId: trimmedNonEmptyStringSchema,
    engineVersion: trimmedNonEmptyStringSchema,
    platform: z.enum(exportPlatformValues),
    architecture: z.enum(exportArchitectureValues),
    abi: trimmedNonEmptyStringSchema.optional(),
    minimumPlatformVersion: trimmedNonEmptyStringSchema,
    graphicsBackends: z
      .array(z.enum(['direct3d11', 'metal', 'opengl', 'opengles', 'webgl2', 'vulkan']))
      .min(1),
    shaderVariants: z.array(z.enum(['glsl-330', 'essl-300', 'metal'])).min(1),
    compiledProjectFormatVersion: z.number().int().positive(),
    playerRuntimeApiVersion: z.number().int().positive(),
    compiledFeatures: z
      .array(trimmedNonEmptyStringSchema)
      .transform((values) => [...new Set(values)].sort()),
    capabilities: capabilityArraySchema,
    buildFlavor: z.enum(exportBuildFlavorValues),
    playerVariant: z.enum(playerTemplateVariantValues),
    packageAccessModes: z
      .array(
        z.enum([
          'sidecar',
          'bundle-resource',
          'web-fetch',
          'android-asset',
          'android-private-copy',
        ]),
      )
      .min(1),
    files: z
      .array(
        z
          .object({
            path: relativeArtifactPathSchema,
            size: z.number().int().nonnegative(),
            mode: z.number().int().nonnegative(),
            sha256: z.string().regex(/^[0-9a-f]{64}$/),
            role: z
              .enum(['player', 'native-dependency', 'system-asset', 'notice', 'symbol', 'support'])
              .optional(),
          })
          .strict(),
      )
      .min(1),
    runtimeDependencies: z.array(
      z
        .object({ path: relativeArtifactPathSchema, kind: z.enum(['library', 'asset', 'notice']) })
        .strict(),
    ),
    windowsImports: z
      .array(z.string().check(z.trim(), z.toLowerCase(), z.regex(/^[a-z0-9_.-]+\.dll$/)))
      .optional(),
    linuxNeeded: z.array(trimmedNonEmptyStringSchema).optional(),
    linuxRpaths: z.array(trimmedNonEmptyStringSchema).optional(),
    macosDependencies: z.array(trimmedNonEmptyStringSchema).optional(),
    macosRpaths: z.array(trimmedNonEmptyStringSchema).optional(),
    macosMachO: z
      .array(
        z
          .object({
            path: relativeArtifactPathSchema,
            dependencies: z.array(trimmedNonEmptyStringSchema),
            rpaths: z.array(trimmedNonEmptyStringSchema),
            uuid: trimmedNonEmptyStringSchema.optional(),
          })
          .strict(),
      )
      .optional(),
    artifacts: z
      .object({
        archive: trimmedNonEmptyStringSchema,
        symbols: trimmedNonEmptyStringSchema,
        sbom: relativeArtifactPathSchema,
        notices: relativeArtifactPathSchema,
      })
      .strict(),
    provenance: z
      .object({
        provider: z.enum(['github-attestation', 'local']),
        subjectDigest: z
          .string()
          .regex(/^[0-9a-f]{64}$/)
          .optional(),
        source: trimmedNonEmptyStringSchema,
      })
      .strict(),
    host: z
      .object({
        assembly: z.enum(['any', 'windows', 'linux', 'macos']),
        requiresToolchain: z.boolean(),
        tools: z.array(trimmedNonEmptyStringSchema).default([]),
      })
      .strict(),
    android: androidTemplateDescriptorSchema.optional(),
  })
  .strict()
  .superRefine((value, context) => {
    if (value.artifacts.notices !== 'licenses/index.json')
      context.addIssue({
        code: 'custom',
        path: ['artifacts', 'notices'],
        message: 'Player templates require the named licenses/index.json catalog.',
      });
    if (value.platform === 'android' && !value.android)
      context.addIssue({
        code: 'custom',
        path: ['android'],
        message: 'Android templates require an Android descriptor section.',
      });
    if (value.platform !== 'android' && value.android)
      context.addIssue({
        code: 'custom',
        path: ['android'],
        message: 'Only Android templates may declare an Android descriptor section.',
      });
  });

const platformProfileBase = z.object({
  format: z.literal(PLATFORM_EXPORT_PROFILE_FORMAT),
  id: trimmedNonEmptyStringSchema,
  label: trimmedNonEmptyStringSchema,
  buildFlavor: z.enum(exportBuildFlavorValues),
  playerVariant: z.enum(playerTemplateVariantValues).optional(),
  compression: z.enum(['default', 'store', 'maximum']).default('default'),
  includeDebugSymbols: z.boolean().default(false),
  excludeUnusedAssets: z.boolean().default(true),
  includeShaderSources: z.boolean().default(false),
  assetMemory: assetMemoryProfileSchema.default({ kind: 'builtin', preset: 'balanced' }),
  localization: exportLocalizationPolicySchema.default({
    locales: ['en'],
    defaultLocale: 'en',
    quality: 'release',
  }),
});

const desktopProfileSchema = platformProfileBase
  .extend({
    target: z.enum(['windows', 'linux', 'macos']),
    architecture: z.enum(['x64', 'arm64']),
    packageAccess: z.enum(['sidecar', 'bundle-resource']),
    desktop: z
      .object({
        artifact: z.enum(['zip', 'tar', 'appimage', 'app-bundle']),
        executableName: trimmedNonEmptyStringSchema,
      })
      .strict(),
  })
  .strict();
const webProfileSchema = platformProfileBase
  .extend({
    target: z.literal('web'),
    architecture: z.literal('wasm32'),
    packageAccess: z.literal('web-fetch'),
    web: z
      .object({
        artifact: z.literal('directory-zip'),
        threaded: z.boolean().default(false),
        pwa: z.boolean().default(false),
        display: z
          .enum(['fullscreen', 'standalone', 'minimal-ui', 'browser'])
          .default('standalone'),
        basePath: z
          .string()
          .regex(
            /^\/$|^\/[a-zA-Z0-9._~!$&'()*+,;=:@%/-]*\/$/,
            'Web base path must begin and end with /.',
          )
          .default('/'),
        serviceWorker: z.enum(['disabled', 'offline']).default('disabled'),
      })
      .strict(),
  })
  .strict();
const androidProfileSchema = nativeOperation(
  'export.android-profile',
  platformProfileBase
    .extend({
      target: z.literal('android'),
      architecture: z.enum(['arm64', 'x86_64']),
      packageAccess: androidPackageAccessSchema,
      android: z
        .object({
          artifact: androidArtifactKindSchema,
          abi: androidAbiSchema,
          minSdk: z.number().int().min(24),
        })
        .strict(),
    })
    .strict()
    .superRefine((value, context) => {
      const expectedAbi = value.architecture === 'arm64' ? 'arm64-v8a' : 'x86_64';
      if (value.android.abi !== expectedAbi)
        context.addIssue({
          code: 'custom',
          path: ['android', 'abi'],
          message: `Architecture '${value.architecture}' requires ABI '${expectedAbi}'.`,
        });
      if (
        (value.android.artifact === 'aab' || value.android.artifact === 'both') &&
        value.buildFlavor === 'release' &&
        value.android.abi !== 'arm64-v8a'
      ) {
        context.addIssue({
          code: 'custom',
          path: ['android', 'abi'],
          message: 'Release AAB exports require the arm64-v8a ABI.',
        });
      }
    }),
);

export const platformExportProfileSchema = z.discriminatedUnion('target', [
  desktopProfileSchema,
  webProfileSchema,
  androidProfileSchema,
]);

export const projectPlatformExportSettingsSchema = z
  .object({
    profiles: z.array(platformExportProfileSchema),
    assetMemoryPolicies: z.array(assetMemoryPolicyDefinitionSchema).default([]),
  })
  .strict();

export type ProjectPlatformExportSettings = z.infer<typeof projectPlatformExportSettingsSchema>;

export function defaultPlatformExportProfile(
  target: ExportPlatform = 'linux',
): PlatformExportProfile {
  const common = {
    format: PLATFORM_EXPORT_PROFILE_FORMAT,
    id: `${target}-release`,
    label: `${target[0]!.toUpperCase()}${target.slice(1)}`,
    buildFlavor: 'release' as const,
    playerVariant: 'standard' as const,
    compression: 'default' as const,
    includeDebugSymbols: false,
    excludeUnusedAssets: true,
    includeShaderSources: false,
    assetMemory: { kind: 'builtin' as const, preset: 'balanced' as const },
    localization: {
      locales: ['en'],
      defaultLocale: 'en',
      quality: 'release' as const,
    },
  };
  if (target === 'web') {
    return platformExportProfileSchema.parse({
      ...common,
      target,
      architecture: 'wasm32',
      packageAccess: 'web-fetch',
      web: {
        artifact: 'directory-zip',
        threaded: true,
        pwa: true,
        display: 'standalone',
        basePath: '/',
        serviceWorker: 'disabled',
      },
    });
  }
  if (target === 'android') {
    return platformExportProfileSchema.parse({
      ...common,
      target,
      architecture: 'arm64',
      packageAccess: 'android-private-copy',
      android: { artifact: 'apk', abi: 'arm64-v8a', minSdk: 24 },
    });
  }
  if (target === 'macos') {
    return platformExportProfileSchema.parse({
      ...common,
      target,
      architecture: 'arm64',
      packageAccess: 'bundle-resource',
      desktop: { artifact: 'app-bundle', executableName: 'Game' },
    });
  }
  return platformExportProfileSchema.parse({
    ...common,
    target,
    architecture: 'x64',
    packageAccess: 'sidecar',
    desktop: { artifact: target === 'windows' ? 'zip' : 'tar', executableName: 'game' },
  });
}

export function defaultProjectPlatformExportSettings(): ProjectPlatformExportSettings {
  return { profiles: [], assetMemoryPolicies: [] };
}

export function parseProjectPlatformExportSettings(value: unknown): ProjectPlatformExportSettings {
  const parsed = projectPlatformExportSettingsSchema.safeParse(value);
  if (!parsed.success) return defaultProjectPlatformExportSettings();
  return parsed.data;
}

export const editorExportLocalStateSchema = z
  .object({
    format: z.literal(EDITOR_EXPORT_LOCAL_STATE_FORMAT),
    lastOutputDirectory: z.string().optional(),
    templateRoots: z.array(z.string()).default([]),
    toolchains: z
      .object({
        androidSdk: z.string().optional(),
        androidNdk: z.string().optional(),
        javaHome: z.string().optional(),
        cmake: z.string().optional(),
      })
      .strict()
      .default({}),
    signing: z
      .object({
        windows: z
          .object({
            command: z.string().min(1),
            args: z.array(z.string()),
            verifyCommand: z.string().min(1),
            verifyArgs: z.array(z.string()),
          })
          .strict()
          .optional(),
        macos: z
          .object({
            identity: z.string().min(1),
            entitlementsPath: z.string().optional(),
            notarizationCommand: z.string().optional(),
            notarizationArgs: z.array(z.string()).optional(),
          })
          .strict()
          .optional(),
        android: z
          .object({
            keystorePath: z.string().min(1),
            keyAlias: z.string().min(1),
            storePasswordReference: signingSecretReferenceSchema,
            keyPasswordReference: signingSecretReferenceSchema,
          })
          .strict()
          .optional(),
      })
      .strict()
      .default({}),
  })
  .strict();

export const userSigningProfileSchema = z.discriminatedUnion('target', [
  z
    .object({
      id: trimmedNonEmptyStringSchema,
      label: trimmedNonEmptyStringSchema,
      target: z.literal('windows'),
      command: z.string().min(1),
      args: z.array(z.string()),
      verifyCommand: z.string().min(1),
      verifyArgs: z.array(z.string()),
    })
    .strict(),
  z
    .object({
      id: trimmedNonEmptyStringSchema,
      label: trimmedNonEmptyStringSchema,
      target: z.literal('macos'),
      identity: z.string().min(1),
      entitlementsPath: z.string().optional(),
      notarizationCommand: z.string().optional(),
      notarizationArgs: z.array(z.string()).optional(),
    })
    .strict(),
  z
    .object({
      id: trimmedNonEmptyStringSchema,
      label: trimmedNonEmptyStringSchema,
      target: z.literal('android'),
      keystorePath: z.string().min(1),
      keyAlias: z.string().min(1),
      storePasswordReference: signingSecretReferenceSchema,
      keyPasswordReference: signingSecretReferenceSchema,
    })
    .strict(),
]);

export const userExportConfigSchema = z
  .object({
    toolchains: z
      .object({
        androidSdk: z.string().optional(),
        androidNdk: z.string().optional(),
        javaHome: z.string().optional(),
        cmake: z.string().optional(),
      })
      .strict()
      .default({}),
    signingProfiles: z.array(userSigningProfileSchema).default([]),
  })
  .strict()
  .superRefine((value, context) => {
    const ids = new Set<string>();
    for (const [index, profile] of value.signingProfiles.entries()) {
      if (!ids.add(profile.id)) {
        context.addIssue({
          code: 'custom',
          path: ['signingProfiles', index, 'id'],
          message: `Duplicate signing profile id '${profile.id}'.`,
        });
      }
    }
  });

export type PlayerBootstrapConfig = z.infer<typeof playerBootstrapConfigSchema>;
export type TemplateDescriptor = z.infer<typeof templateDescriptorSchema>;
export type PlatformExportProfile = z.infer<typeof platformExportProfileSchema>;
export type EditorExportLocalState = z.infer<typeof editorExportLocalStateSchema>;
export type UserSigningProfile = z.infer<typeof userSigningProfileSchema>;
export type UserExportConfig = z.infer<typeof userExportConfigSchema>;

export const templateCompatibilityRequirementsSchema = z
  .object({
    profile: platformExportProfileSchema,
    compiledProjectFormatVersion: z.literal(COMPILED_PROJECT_FORMAT_VERSION),
    playerRuntimeApiVersion: z.literal(PLAYER_RUNTIME_API_VERSION),
    shaderVariants: z.array(z.enum(['glsl-330', 'essl-300', 'metal'])).default([]),
    graphicsBackends: z
      .array(z.enum(['direct3d11', 'metal', 'opengl', 'opengles', 'webgl2', 'vulkan']))
      .default([]),
    capabilities: capabilityArraySchema.default([]),
    requiredFeatures: z.array(trimmedNonEmptyStringSchema).default([]),
    host: z
      .object({
        platform: z.enum(['windows', 'linux', 'macos']),
        availableTools: z.array(z.string()),
      })
      .optional(),
  })
  .strict();
export type TemplateCompatibilityRequirements = z.infer<
  typeof templateCompatibilityRequirementsSchema
>;
export interface TemplateCompatibilityDiagnostic {
  code: string;
  path: string;
  message: string;
}
export interface TemplateCompatibilityResult {
  compatible: boolean;
  diagnostics: TemplateCompatibilityDiagnostic[];
}

export const templateRegistryEntrySchema = z
  .object({
    format: z.literal(TEMPLATE_REGISTRY_FORMAT),
    templateId: z.string().min(1),
    buildId: z.string().min(1),
    descriptorSha256: z.string().regex(/^[0-9a-f]{64}$/),
    archiveSha256: z.string().regex(/^[0-9a-f]{64}$/),
    installedAt: z.string().datetime(),
    origin: z.string().min(1),
    trust: z.enum(['official', 'local-untrusted']),
    verified: z.boolean(),
  })
  .strict();
export type TemplateRegistryEntry = z.infer<typeof templateRegistryEntrySchema>;
export interface TemplateRegistryQuery {
  platform?: ExportPlatform;
  architecture?: string;
  buildFlavor?: 'debug' | 'release';
  playerVariant?: (typeof playerTemplateVariantValues)[number];
}
export interface InstalledTemplate {
  entry: TemplateRegistryEntry;
  descriptor: TemplateDescriptor;
  status: 'installed' | 'corrupted' | 'untrusted';
  compatibility?: TemplateCompatibilityResult;
}
export interface TemplateInstallRequest {
  archivePath: string;
  force?: boolean;
  archiveSha256?: string;
  origin?: string;
  officialProvenance?: { archiveSha256: string; descriptorSha256: string; source: string };
}
export interface TemplateInstallResult {
  success: boolean;
  entry?: TemplateRegistryEntry;
  diagnostics: TemplateCompatibilityDiagnostic[];
}
export const templateDownloadRequestSchema = z
  .object({
    platform: z.enum(exportPlatformValues),
    architecture: trimmedNonEmptyStringSchema,
    buildFlavor: z.enum(exportBuildFlavorValues),
    playerVariant: z.enum(playerTemplateVariantValues).optional(),
    webThreaded: z.boolean().optional(),
  })
  .strict()
  .superRefine((value, context) => {
    if (value.platform === 'web' && value.webThreaded === undefined)
      context.addIssue({
        code: 'custom',
        path: ['webThreaded'],
        message: 'Web template downloads require a threading mode.',
      });
  });
export type TemplateDownloadRequest = z.infer<typeof templateDownloadRequestSchema>;
export interface TemplateDownloadResult extends TemplateInstallResult {
  template?: InstalledTemplate;
}
export interface TemplateResolveRequest {
  requirements: TemplateCompatibilityRequirements;
}
export interface TemplateResolveResult {
  success: boolean;
  token?: string;
  template?: InstalledTemplate;
  diagnostics: TemplateCompatibilityDiagnostic[];
}
export const templateRegistryIndexSchema = z
  .object({
    format: z.literal(TEMPLATE_REGISTRY_INDEX_FORMAT),
    generatedAt: z.string(),
    release: z.string().regex(/^v\d+\.\d+\.\d+(?:-[0-9A-Za-z.-]+)?$/),
    templates: z.array(
      z
        .object({
          templateId: z.string(),
          buildId: z.string(),
          platform: z.enum(exportPlatformValues),
          architecture: z.string(),
          buildFlavor: z.enum(exportBuildFlavorValues),
          playerVariant: z.enum(playerTemplateVariantValues),
          webThreaded: z.boolean().optional(),
          archive: z.string(),
          archiveSha256: z.string().regex(/^[0-9a-f]{64}$/),
          descriptorSha256: z.string().regex(/^[0-9a-f]{64}$/),
          symbols: z.string(),
          sbom: z.string(),
          notices: z.string(),
          provenance: z.string(),
        })
        .strict(),
    ),
  })
  .strict();

export const stagedFileOriginValues = [
  'template',
  'runtime-package',
  'system-asset',
  'icon',
  'native-dependency',
  'notice',
  'generated-metadata',
] as const;
export type StagedFileOrigin = (typeof stagedFileOriginValues)[number];
export type PlatformStageDiagnostic = ProjectValidationDiagnostic;
export interface StagedFileEntry {
  path: string;
  origin: StagedFileOrigin;
  originId: string;
  size: number;
  mode: number;
  sha256: string;
}
export interface PlatformCapabilityMetadata {
  androidPermissions: string[];
  androidFeatures: string[];
  webRequirements: string[];
  desktopFeatures: string[];
}
export interface PlatformDeploymentModel {
  target: ExportPlatform;
  architecture: string;
  buildFlavor: 'debug' | 'release';
  applicationId: string;
  displayName: string;
  versionName: string;
  saveNamespace: string;
  capabilities: ExportCapability[];
  capabilityMetadata: PlatformCapabilityMetadata;
  display: z.infer<typeof normalizedPlatformDisplayMetadataSchema>;
  packageAccess: string;
  templateId: string;
  buildId: string;
  compiledProjectFormatVersion: number;
  playerRuntimeApiVersion: typeof PLAYER_RUNTIME_API_VERSION;
  assetMemory: ResolvedAssetMemoryPolicy;
  android?: {
    applicationId: string;
    versionCode: number;
    versionName: string;
    allowBackup: boolean;
    isGame: boolean;
    minSdk: number;
    targetSdk: number;
    compileSdk: number;
    abi: 'arm64-v8a' | 'x86_64';
    artifacts: Array<'apk' | 'aab'>;
    packageAccess: 'android-asset' | 'android-private-copy';
    orientation: 'landscape' | 'portrait';
  };
}
export interface PlatformExportManifest {
  format: typeof PLATFORM_EXPORT_MANIFEST_FORMAT;
  deployment: PlatformDeploymentModel;
  files: StagedFileEntry[];
}
export interface PlatformStageRequest {
  operationId: string;
  profile: PlatformExportProfile;
  assetMemoryPolicies?: AssetMemoryPolicyDefinition[];
  templateToken: string;
  outputDirectory: string;
  packagePath: string;
  iconSourcePath?: string;
  systemAssetsRoot?: string;
  runtimePackageEvidence: {
    sourceFingerprint: string;
    packageSha256: string;
  };
  identity: {
    displayName: string;
    shortName?: string;
    applicationId: string;
    saveNamespace: string;
    versionName: string;
    defaultLocale?: string;
    themeColor?: string;
    backgroundColor?: string;
    webManifestId?: string;
    linuxDesktopId?: string;
    macosCategory?: string;
    macosMicrophoneUsageDescription?: string;
    androidVersionCode?: number;
    androidAllowBackup?: boolean;
    androidIsGame?: boolean;
    localized?: Record<string, { displayName?: string; shortName?: string; description?: string }>;
  };
  display: z.infer<typeof normalizedPlatformDisplayMetadataSchema>;
  runtimeDisplay: z.infer<typeof playerDisplayMetadataSchema>;
  accessibility: z.infer<typeof playerAccessibilityMetadataSchema>;
  capabilities?: ExportCapability[];
  playerRuntimeApiVersion: typeof PLAYER_RUNTIME_API_VERSION;
  host?: { platform: 'windows' | 'linux' | 'macos'; availableTools: string[] };
  // Signing inputs are deliberately request-local.  They are sourced from editor
  // secure settings or CI and must never be persisted in a project profile.
  windowsSigning?: {
    command: string;
    args: string[];
    verifyCommand?: string;
    verifyArgs?: string[];
  };
  linuxAppImageTool?: string;
  macosSigning?: { identity: string; entitlementsPath?: string };
  macosNotarization?: { command: string; args: string[] };
  macosDmg?: { command: string; args: string[] };
  androidToolchain?: {
    androidSdk?: string;
    androidNdk?: string;
    javaHome?: string;
    cmake?: string;
  };
  androidSigning?: {
    keystorePath: string;
    keyAlias: string;
    storePassword: string;
    keyPassword: string;
  };
}

export interface PlatformStageResult {
  ok: boolean;
  success: boolean;
  cancelled: boolean;
  operationId: string;
  signingRequested?: boolean;
  signingApplied?: boolean;
  templateToken?: string;
  outputDirectory?: string;
  archivePath?: string;
  symbolArchivePath?: string;
  artifacts?: Array<{
    kind:
      | 'directory'
      | 'archive'
      | 'appimage'
      | 'app-bundle'
      | 'dmg'
      | 'symbols'
      | 'signing-report'
      | 'export-report'
      | 'apk'
      | 'aab'
      | 'apk-set';
    path: string;
    size?: number;
  }>;
  webMetrics?: {
    compressedDownloadBytes: number;
    uncompressedPackageBytes: number;
    estimatedPeakStartupBytes: number;
  };
  diagnostics: PlatformStageDiagnostic[];
  deployment?: PlatformDeploymentModel;
  manifest?: PlatformExportManifest;
}

export type ExportSigningState = {
  windows?: { command: string; args: string[]; verifyCommand: string; verifyArgs: string[] };
  macos?: {
    identity: string;
    entitlementsPath?: string;
    notarizationCommand?: string;
    notarizationArgs?: string[];
  };
  android?: {
    keystorePath: string;
    keyAlias: string;
    storePasswordReference: string;
    keyPasswordReference: string;
  };
};

export function userSigningProfileToExportSigningState(
  profile: UserSigningProfile,
): ExportSigningState {
  if (profile.target === 'windows') {
    return {
      windows: {
        command: profile.command,
        args: profile.args,
        verifyCommand: profile.verifyCommand,
        verifyArgs: profile.verifyArgs,
      },
    };
  }
  if (profile.target === 'macos') {
    return {
      macos: {
        identity: profile.identity,
        ...(profile.entitlementsPath ? { entitlementsPath: profile.entitlementsPath } : {}),
        ...(profile.notarizationCommand
          ? {
              notarizationCommand: profile.notarizationCommand,
              notarizationArgs: profile.notarizationArgs ?? [],
            }
          : {}),
      },
    };
  }
  return {
    android: {
      keystorePath: profile.keystorePath,
      keyAlias: profile.keyAlias,
      storePasswordReference: profile.storePasswordReference,
      keyPasswordReference: profile.keyPasswordReference,
    },
  };
}

export interface ProjectPlatformExportRequest {
  projectPath?: string;
  project?: unknown;
  projectRoot?: string;
  profileId: string;
  outputDirectory: string;
  operationId?: string;
  templateToken?: string;
  checkOnly?: boolean;
  force?: boolean;
  allowUntrustedTemplate?: boolean;
  allowIdentityChange?: boolean;
  allowLocalizationWarnings?: boolean;
  sign?: boolean;
  runtimeOptions?: {
    excludeUnusedAssets?: boolean;
    includeShaderSources?: boolean;
  };
  preparedRuntimeArtifact?: PreparedRuntimeArtifact;
  localState?: {
    androidSdk?: string;
    androidNdk?: string;
    javaHome?: string;
    cmake?: string;
    signing?: ExportSigningState;
  };
}

export type NativeProjectPlatformExportRequest = Omit<
  ProjectPlatformExportRequest,
  'projectPath' | 'projectRoot' | 'project' | 'preparedRuntimeArtifact' | 'runtimeOptions'
> & { expectedRevision: number };

const projectPlatformExportRequestSchema = z
  .object({
    projectPath: z.string().min(1).optional(),
    project: z.unknown().optional(),
    projectRoot: z.string().min(1).optional(),
    profileId: z.string().min(1),
    outputDirectory: z.string().min(1),
    operationId: z.string().min(1).optional(),
    templateToken: z.string().min(1).optional(),
    checkOnly: z.boolean().optional(),
    force: z.boolean().optional(),
    allowUntrustedTemplate: z.boolean().optional(),
    allowIdentityChange: z.boolean().optional(),
    allowLocalizationWarnings: z.boolean().optional(),
    sign: z.boolean().optional(),
    runtimeOptions: z
      .object({
        excludeUnusedAssets: z.boolean().optional(),
        includeShaderSources: z.boolean().optional(),
      })
      .strict()
      .optional(),
    preparedRuntimeArtifact: preparedRuntimeArtifactSchema.optional(),
    localState: z
      .object({
        androidSdk: z.string().optional(),
        androidNdk: z.string().optional(),
        javaHome: z.string().optional(),
        cmake: z.string().optional(),
        signing: z
          .object({
            windows: z
              .object({
                command: z.string().min(1),
                args: z.array(z.string()),
                verifyCommand: z.string().min(1),
                verifyArgs: z.array(z.string()),
              })
              .strict()
              .optional(),
            macos: z
              .object({
                identity: z.string().min(1),
                entitlementsPath: z.string().optional(),
                notarizationCommand: z.string().optional(),
                notarizationArgs: z.array(z.string()).optional(),
              })
              .strict()
              .optional(),
            android: z
              .object({
                keystorePath: z.string().min(1),
                keyAlias: z.string().min(1),
                storePasswordReference: signingSecretReferenceSchema,
                keyPasswordReference: signingSecretReferenceSchema,
              })
              .strict()
              .optional(),
          })
          .strict()
          .optional(),
      })
      .strict()
      .optional(),
  })
  .strict()
  .refine((value) => Boolean(value.projectPath || (value.project && value.projectRoot)), {
    message: 'A project path or an in-memory project with projectRoot is required.',
    path: ['project'],
  });

export type PlatformExportProgressStage =
  | 'validating'
  | 'compiling-shaders'
  | 'compiling-project'
  | 'resolving-template'
  | 'writing-package'
  | 'generating-metadata'
  | 'staging'
  | 'finalizing'
  | 'verifying';

export interface PlatformExportProgressEvent {
  operationId: string;
  stage: PlatformExportProgressStage;
  message: string;
}

export const parsePlayerBootstrapConfig = (value: unknown): PlayerBootstrapConfig =>
  playerBootstrapConfigSchema.parse(value);
export const parseTemplateDescriptor = (value: unknown): TemplateDescriptor =>
  templateDescriptorSchema.parse(value);
export const parsePlatformExportProfile = (value: unknown): PlatformExportProfile =>
  platformExportProfileSchema.parse(value);
export const parseProjectPlatformExportRequest = (value: unknown): ProjectPlatformExportRequest =>
  projectPlatformExportRequestSchema.parse(value) as ProjectPlatformExportRequest;
export const parseEditorExportLocalState = (value: unknown): EditorExportLocalState =>
  editorExportLocalStateSchema.parse(value);
export const parseUserExportConfig = (value: unknown): UserExportConfig =>
  userExportConfigSchema.parse(value);
export const defaultUserExportConfig = (): UserExportConfig =>
  userExportConfigSchema.parse({
    toolchains: {},
    signingProfiles: [],
  });
