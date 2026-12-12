import { z } from 'zod';
import type { PackageExportOptions } from '../editor-tooling';
import { assetKindValues, type AssetKind } from './authoring-assets';
import { exportProfileSchema, type ExportProfileData } from './authoring-export';
import { compiledProjectWireSchema, type CompiledProjectWire } from './compiled-project';
import type { ProjectValidationDiagnostic } from './project-diagnostic-projection';
import { shaderMaterialProjectWireSchema } from './shader-material-project';

export const PREPARED_RUNTIME_ARTIFACT_SCHEMA = 'noveltea.prepared-runtime-artifact' as const;

export interface ExportFileEntry {
  expectedSha256?: string;
  source: string;
  packagePath: string;
  storage: 'auto' | 'stored' | 'compressed';
  assetId: string;
  kind: AssetKind | 'script-source' | 'shader-source' | 'prepared-media' | 'prepared-model-image';
}

export type PackageFileEntry = ExportFileEntry;

export interface PreparedRuntimePackageOptions {
  kind: NonNullable<PackageExportOptions['kind']>;
  projectName: string;
  projectVersion: string;
  createdBy: string;
  includeChecksums: boolean;
  stripShaderSources: boolean;
  shaderAssetRoot?: string;
  shaderVariants: string[];
  shaderMaterialMetadata?: z.infer<typeof shaderMaterialProjectWireSchema>;
  requiredShaderBinaryPaths: string[];
  fileEntries: Array<{
    source: string;
    packagePath: string;
    storage: 'auto' | 'stored' | 'compressed';
    expectedSha256?: string;
  }>;
  textEntries: Array<{
    text: string;
    packagePath: string;
    storage: 'auto' | 'stored' | 'compressed';
  }>;
  requiredSeekablePaths: string[];
  display: NonNullable<PackageExportOptions['display']>;
  accessibility: NonNullable<PackageExportOptions['accessibility']>;
  platform: NonNullable<PackageExportOptions['platform']>;
}

export interface ExportManifestPreview {
  projectName: string;
  projectVersion: string;
  entryCount: number;
  assetCount: number;
  shaderVariants: string[];
  requiredShaderBinaryPaths: string[];
  display: NonNullable<PackageExportOptions['display']>;
  accessibility: NonNullable<PackageExportOptions['accessibility']>;
  platform: NonNullable<PackageExportOptions['platform']>;
}

export interface PreparedRuntimeArtifact {
  schema: typeof PREPARED_RUNTIME_ARTIFACT_SCHEMA;
  sourceFingerprint: string;
  recoveryFingerprint?: unknown;
  profile: ExportProfileData;
  compiledProject: CompiledProjectWire;
  gameplayJson: string;
  shaderMaterialMetadata?: z.infer<typeof shaderMaterialProjectWireSchema>;
  requiredShaderBinaryPaths: string[];
  fileEntries: ExportFileEntry[];
  manifestPreview: ExportManifestPreview;
  packageOptions: PreparedRuntimePackageOptions;
  localization: {
    includedLocales: string[];
    defaultLocale: string;
    quality: 'development' | 'release' | 'reviewed-release';
    sourceFallback: { messageCount: number; assetCount: number };
  };
  diagnostics: ProjectValidationDiagnostic[];
}

const preparedLocalizationSchema = z
  .object({
    includedLocales: z.array(z.string().min(1)).min(1),
    defaultLocale: z.string().min(1),
    quality: z.enum(['development', 'release', 'reviewed-release']),
    sourceFallback: z
      .object({
        messageCount: z.number().int().nonnegative(),
        assetCount: z.number().int().nonnegative(),
      })
      .strict(),
  })
  .strict();

const diagnosticSchema = z
  .object({
    severity: z.enum(['info', 'warning', 'error']),
    code: z.string().min(1),
    path: z.string(),
    message: z.string(),
    category: z.string().optional(),
    boundaries: z.array(z.enum(['authoring', 'runtime-package', 'platform-export'])),
    ownerPaths: z.array(z.string()),
  })
  .strict();

const fileEntrySchema = z
  .object({
    expectedSha256: z
      .string()
      .regex(/^sha256:[0-9a-f]{64}$/)
      .optional(),
    source: z.string(),
    packagePath: z.string(),
    storage: z.enum(['auto', 'stored', 'compressed']),
    assetId: z.string(),
    kind: z.union([
      z.enum(assetKindValues),
      z.literal('script-source'),
      z.literal('shader-source'),
      z.literal('prepared-media'),
      z.literal('prepared-model-image'),
    ]),
  })
  .strict();

const displaySchema = z
  .object({
    reference_resolution: z.object({ width: z.number(), height: z.number() }).strict(),
    world_raster_policy: z.enum(['capped', 'native']),
    bar_color: z.string(),
  })
  .strict();

const accessibilitySchema = z
  .object({
    ui_scale: z.object({ enabled: z.boolean(), minimum: z.number(), maximum: z.number() }).strict(),
    text_scale: z
      .object({ enabled: z.boolean(), minimum: z.number(), maximum: z.number() })
      .strict(),
  })
  .strict();

const platformSchema = z
  .object({
    orientation: z.enum(['landscape', 'portrait']),
    desktop: z
      .object({
        initialWidth: z.number(),
        initialHeight: z.number(),
        arguments: z.array(z.string()),
      })
      .strict(),
    web: z.object({ orientation: z.enum(['landscape', 'portrait']), query: z.string() }).strict(),
    android: z
      .object({
        orientation: z.enum(['landscape', 'portrait']),
        gradleProperty: z.string(),
        screenOrientation: z.enum(['sensorLandscape', 'sensorPortrait']),
      })
      .strict(),
  })
  .strict();

const packageOptionsSchema = z
  .object({
    kind: z.enum(['runtime', 'editable']),
    projectName: z.string(),
    projectVersion: z.string(),
    createdBy: z.string(),
    includeChecksums: z.boolean(),
    stripShaderSources: z.boolean(),
    shaderAssetRoot: z.string().optional(),
    shaderVariants: z.array(z.string()),
    shaderMaterialMetadata: shaderMaterialProjectWireSchema.optional(),
    requiredShaderBinaryPaths: z.array(z.string()),
    fileEntries: z.array(
      fileEntrySchema.pick({ source: true, packagePath: true, storage: true }).extend({
        expectedSha256: z
          .string()
          .regex(/^sha256:[0-9a-f]{64}$/)
          .optional(),
      }),
    ),
    textEntries: z.array(
      z
        .object({
          text: z.string(),
          packagePath: z.string(),
          storage: z.enum(['auto', 'stored', 'compressed']),
        })
        .strict(),
    ),
    requiredSeekablePaths: z.array(z.string()),
    display: displaySchema,
    accessibility: accessibilitySchema,
    platform: platformSchema,
  })
  .strict();

const manifestPreviewSchema = z
  .object({
    projectName: z.string(),
    projectVersion: z.string(),
    entryCount: z.number().int().nonnegative(),
    assetCount: z.number().int().nonnegative(),
    shaderVariants: z.array(z.string()),
    requiredShaderBinaryPaths: z.array(z.string()),
    display: displaySchema,
    accessibility: accessibilitySchema,
    platform: platformSchema,
  })
  .strict();

export const preparedRuntimeArtifactSchema = z
  .object({
    schema: z.literal(PREPARED_RUNTIME_ARTIFACT_SCHEMA),
    sourceFingerprint: z.string().regex(/^fnv1a:[0-9a-f]{8}$/),
    recoveryFingerprint: z.unknown().optional(),
    profile: exportProfileSchema,
    compiledProject: compiledProjectWireSchema,
    gameplayJson: z.string(),
    shaderMaterialMetadata: shaderMaterialProjectWireSchema.optional(),
    requiredShaderBinaryPaths: z.array(z.string()),
    fileEntries: z.array(fileEntrySchema),
    manifestPreview: manifestPreviewSchema,
    packageOptions: packageOptionsSchema,
    localization: preparedLocalizationSchema,
    diagnostics: z.array(diagnosticSchema),
  })
  .strict();
