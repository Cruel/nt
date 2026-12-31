import { z } from 'zod';
import { nativeOperation } from './native-schema-operations';
import type { AuthoringRecordBase } from './authoring-project';
import { withSchemaDocumentation } from './schema-documentation';
import { entityIdSchema } from './authoring-common';
import { materialRefSchema } from './authoring-flow';
import { videoEncodingSettingsSchema } from './authoring-video';

export const assetKindValues = [
  'image',
  'font',
  'audio',
  'video',
  'text',
  'data',
  'binary',
  'model',
] as const;

export type AssetKind = (typeof assetKindValues)[number];

export const imageSamplingValues = ['linear', 'nearest'] as const;
export type ImageSampling = (typeof imageSamplingValues)[number];

export const audioLoopRangeSchema = z
  .object({
    startMs: z.number().int().nonnegative().max(Number.MAX_SAFE_INTEGER),
    endMs: z.number().int().positive().max(Number.MAX_SAFE_INTEGER),
  })
  .strict();
export type AudioLoopRange = z.infer<typeof audioLoopRangeSchema>;

export const imageAssetMetadataSchema = z
  .object({
    width: z.number().int().positive().max(65535),
    height: z.number().int().positive().max(65535),
    hasAlpha: z.boolean(),
    orientation: z.union([
      z.literal(1),
      z.literal(2),
      z.literal(3),
      z.literal(4),
      z.literal(5),
      z.literal(6),
      z.literal(7),
      z.literal(8),
    ]),
  })
  .strict();
export type ImageAssetMetadata = z.infer<typeof imageAssetMetadataSchema>;

export const assetAliasPattern = /^[a-z][a-z0-9]*(?:[._-][a-z0-9]+)*$/;

export const assetSourceSchema = z
  .object({
    type: z.literal('project-file'),
    path: z.string().min(1),
  })
  .strict();

export const assetAttachmentPurposeValues = [
  'distribution-notice',
  'authoring-source',
  'reference',
  'other',
] as const;
export type AssetAttachmentPurpose = (typeof assetAttachmentPurposeValues)[number];

const excludedAttachmentSegments = new Set([
  '.git',
  '.hg',
  '.svn',
  '.noveltea',
  'node_modules',
  'build',
  'dist',
  'out',
  '.cache',
]);

export function isSafeProjectAttachmentPath(value: string): boolean {
  return (
    isSafeProjectAssetPath(value) &&
    value.length <= 2048 &&
    !['project.yaml', '.gitignore', '.gitattributes', '.gitmodules', 'ntproject.json'].includes(
      value.toLowerCase(),
    ) &&
    value.split('/').every((segment) => !excludedAttachmentSegments.has(segment.toLowerCase()))
  );
}

export const assetAttachmentSchema = z
  .object({
    path: nativeOperation(
      'asset.attachment-path',
      z
        .string()
        .refine(
          isSafeProjectAttachmentPath,
          'Attachment must be a portable Project-contained path.',
        ),
    ),
    purpose: z.enum(assetAttachmentPurposeValues),
    displayName: nativeOperation('string.trim', z.string().trim()).min(1).max(256).optional(),
    sourceBaselineHash: z
      .string()
      .regex(/^sha256:[0-9a-f]{64}$/u)
      .optional(),
    assetBaselineHash: z
      .string()
      .regex(/^sha256:[0-9a-f]{64}$/u)
      .optional(),
  })
  .strict();

export type AssetAttachment = z.infer<typeof assetAttachmentSchema>;

const modelNameSelectorSchema = z
  .object({
    name: z.string(),
    occurrence: z.number().int().min(0).max(0xffffffff).optional(),
  })
  .strict();

const modelBindingFields = {
  bindingKey: entityIdSchema,
  sourceRevision: z
    .string()
    .regex(/^sha256:[0-9a-f]{64}$/u)
    .optional(),
};

export const modelTextureChannelValues = [
  'baseColor',
  'metallicRoughness',
  'normal',
  'occlusion',
  'emissive',
] as const;
export type ModelTextureChannel = (typeof modelTextureChannelValues)[number];
const modelImageRefSchema = z
  .object({
    $ref: z.object({ collection: z.literal('assets'), id: entityIdSchema }).strict(),
  })
  .strict();
export const modelTextureChannelsSchema = z
  .object({
    baseColor: modelImageRefSchema.optional(),
    metallicRoughness: modelImageRefSchema.optional(),
    normal: modelImageRefSchema.optional(),
    occlusion: modelImageRefSchema.optional(),
    emissive: modelImageRefSchema.optional(),
  })
  .strict();

export const modelBindingSchema = z.discriminatedUnion('kind', [
  z
    .object({
      ...modelBindingFields,
      kind: z.literal('node'),
      scene: modelNameSelectorSchema,
      path: z.array(modelNameSelectorSchema).min(1).max(64),
    })
    .strict(),
  z
    .object({
      ...modelBindingFields,
      kind: z.literal('clip'),
      clip: modelNameSelectorSchema,
    })
    .strict(),
  z
    .object({
      ...modelBindingFields,
      kind: z.literal('material'),
      sourceMaterial: modelNameSelectorSchema,
      material: materialRefSchema.optional(),
      textureOverrides: modelTextureChannelsSchema.optional(),
    })
    .strict(),
  z
    .object({
      ...modelBindingFields,
      kind: z.literal('morph'),
      target: z.union([
        z.object({ name: z.string().min(1) }).strict(),
        z
          .object({
            mesh: z.number().int().nonnegative(),
            ordinal: z.number().int().min(0).max(63),
          })
          .strict(),
        z
          .object({
            node: z.number().int().nonnegative(),
            ordinal: z.number().int().min(0).max(63),
          })
          .strict(),
      ]),
    })
    .strict(),
]);
export type ModelBinding = z.infer<typeof modelBindingSchema>;

export const videoSubtitleTrackSchema = z
  .object({
    locale: z.string().min(1).max(64),
    asset: z
      .object({
        $ref: z.object({ collection: z.literal('assets'), id: entityIdSchema }).strict(),
      })
      .strict(),
  })
  .strict();
export type VideoSubtitleTrack = z.infer<typeof videoSubtitleTrackSchema>;

export const videoPlaybackMarkerSchema = z
  .object({
    id: entityIdSchema,
    timeMs: z.number().int().nonnegative(),
  })
  .strict();
export type VideoPlaybackMarker = z.infer<typeof videoPlaybackMarkerSchema>;

export const videoMarkerLocaleOverrideSchema = z
  .object({
    locale: z.string().min(1).max(64),
    markers: z.array(videoPlaybackMarkerSchema),
  })
  .strict();
export type VideoMarkerLocaleOverride = z.infer<typeof videoMarkerLocaleOverrideSchema>;

export const assetDataSchema = withSchemaDocumentation(
  nativeOperation(
    'asset.validate',
    z
      .object({
        kind: z.enum(assetKindValues),
        source: assetSourceSchema,
        attachments: z.array(assetAttachmentSchema).optional(),
        aliases: z.array(z.string()).default([]),
        sampling: z.enum(imageSamplingValues).optional(),
        mimeType: z.string().optional(),
        extension: z.string().optional(),
        byteSize: z.number().nonnegative().optional(),
        contentHash: z.string().optional(),
        importedAt: z.string().optional(),
        originalName: z.string().optional(),
        originalPath: z.string().optional(),
        imageMetadata: imageAssetMetadataSchema.nullable(),
        audioLoop: audioLoopRangeSchema.optional(),
        speechSidecar: z.literal(true).optional(),
        videoEncoding: videoEncodingSettingsSchema.optional(),
        videoSubtitles: z.array(videoSubtitleTrackSchema).optional(),
        videoMarkers: z.array(videoPlaybackMarkerSchema).optional(),
        videoMarkerOverrides: z.array(videoMarkerLocaleOverrideSchema).optional(),
        modelBindings: z.array(modelBindingSchema).optional(),
        modelDependencies: z
          .array(
            nativeOperation(
              'asset.attachment-path',
              z
                .string()
                .refine(
                  isSafeProjectAttachmentPath,
                  'Model dependency must be a portable Project-contained path.',
                ),
            ),
          )
          .optional(),
        preview: z
          .object({
            thumbnailRevision: z.string().optional(),
            durationSeconds: z.number().nonnegative().optional(),
          })
          .strict()
          .optional(),
      })
      .strict()
      .superRefine((asset, context) => {
        const used = new Set<string>();
        (asset.attachments ?? []).forEach((attachment, index) => {
          // Paths are canonical POSIX Project-relative names; one physical file has one purpose per Asset.
          if (used.has(attachment.path))
            context.addIssue({
              code: 'custom',
              path: ['attachments', index, 'path'],
              message: 'Attachment file is already associated with this Asset.',
            });
          used.add(attachment.path);
        });
        if (asset.kind === 'image' && asset.imageMetadata === null)
          context.addIssue({
            code: 'custom',
            path: ['imageMetadata'],
            message: 'Image metadata is required.',
          });
        if (asset.kind !== 'image' && asset.imageMetadata !== null)
          context.addIssue({
            code: 'custom',
            path: ['imageMetadata'],
            message: 'Only image assets may have image metadata.',
          });
        if (asset.audioLoop) {
          if (asset.kind !== 'audio')
            context.addIssue({
              code: 'custom',
              path: ['audioLoop'],
              message: 'Only audio Assets may have loop markers.',
            });
          if (asset.audioLoop.startMs >= asset.audioLoop.endMs)
            context.addIssue({
              code: 'custom',
              path: ['audioLoop', 'endMs'],
              message: 'Audio loop end must be after its start.',
            });
          if (
            asset.preview?.durationSeconds !== undefined &&
            asset.audioLoop.endMs > asset.preview.durationSeconds * 1000
          )
            context.addIssue({
              code: 'custom',
              path: ['audioLoop', 'endMs'],
              message: 'Audio loop end exceeds cached duration.',
            });
        }
        if (asset.videoEncoding !== undefined && asset.kind !== 'video')
          context.addIssue({
            code: 'custom',
            path: ['videoEncoding'],
            message: 'Only video Assets may have video encoding settings.',
          });
        if (asset.speechSidecar && asset.kind !== 'audio')
          context.addIssue({
            code: 'custom',
            path: ['speechSidecar'],
            message: 'Only audio Assets may own a Speech Sidecar.',
          });
        if (asset.videoSubtitles !== undefined && asset.kind !== 'video')
          context.addIssue({
            code: 'custom',
            path: ['videoSubtitles'],
            message: 'Only video Assets may declare subtitle tracks.',
          });
        const subtitleLocales = new Set<string>();
        for (const [index, track] of (asset.videoSubtitles ?? []).entries()) {
          if (subtitleLocales.has(track.locale))
            context.addIssue({
              code: 'custom',
              path: ['videoSubtitles', index, 'locale'],
              message: `Duplicate subtitle track locale '${track.locale}'.`,
            });
          subtitleLocales.add(track.locale);
        }
        if (asset.videoMarkers !== undefined && asset.kind !== 'video')
          context.addIssue({
            code: 'custom',
            path: ['videoMarkers'],
            message: 'Only video Assets may declare Playback Markers.',
          });
        const markerIds = new Set<string>(['start', 'end']);
        for (const [index, marker] of (asset.videoMarkers ?? []).entries()) {
          if (markerIds.has(marker.id))
            context.addIssue({
              code: 'custom',
              path: ['videoMarkers', index, 'id'],
              message: `Playback Marker ID '${marker.id}' must be unique and non-reserved.`,
            });
          markerIds.add(marker.id);
        }
        if (asset.videoMarkerOverrides !== undefined && asset.kind !== 'video')
          context.addIssue({
            code: 'custom',
            path: ['videoMarkerOverrides'],
            message: 'Only video Assets may declare Playback Marker overrides.',
          });
        const overrideLocales = new Set<string>();
        for (const [index, entry] of (asset.videoMarkerOverrides ?? []).entries()) {
          if (overrideLocales.has(entry.locale))
            context.addIssue({
              code: 'custom',
              path: ['videoMarkerOverrides', index, 'locale'],
              message: `Duplicate Playback Marker override locale '${entry.locale}'.`,
            });
          overrideLocales.add(entry.locale);
          const localeMarkerIds = new Set<string>(['start', 'end']);
          for (const [markerIndex, marker] of entry.markers.entries()) {
            if (localeMarkerIds.has(marker.id))
              context.addIssue({
                code: 'custom',
                path: ['videoMarkerOverrides', index, 'markers', markerIndex, 'id'],
                message: `Playback Marker override ID '${marker.id}' must be unique and non-reserved.`,
              });
            localeMarkerIds.add(marker.id);
          }
        }
        if (asset.kind === 'model' && !/\.(glb|gltf|vrm|vrma)$/iu.test(asset.source.path))
          context.addIssue({
            code: 'custom',
            path: ['source', 'path'],
            message: 'Model Assets require a .glb, .gltf, .vrm or .vrma source.',
          });
        if (asset.modelBindings !== undefined && asset.kind !== 'model')
          context.addIssue({
            code: 'custom',
            path: ['modelBindings'],
            message: 'Only Model Assets may declare Model Bindings.',
          });
        if (asset.modelDependencies !== undefined && asset.kind !== 'model')
          context.addIssue({
            code: 'custom',
            path: ['modelDependencies'],
            message: 'Only Model Assets may declare Model dependencies.',
          });
        const dependencyPaths = new Set<string>();
        for (const [index, path] of (asset.modelDependencies ?? []).entries()) {
          if (path === asset.source.path || dependencyPaths.has(path))
            context.addIssue({
              code: 'custom',
              path: ['modelDependencies', index],
              message: 'Model dependency must be distinct from the source and other dependencies.',
            });
          dependencyPaths.add(path);
        }
        const bindingKeys = new Set<string>();
        for (const [index, binding] of (asset.modelBindings ?? []).entries()) {
          if (bindingKeys.has(binding.bindingKey))
            context.addIssue({
              code: 'custom',
              path: ['modelBindings', index, 'bindingKey'],
              message: 'Model Binding key must be unique.',
            });
          bindingKeys.add(binding.bindingKey);
          const selectors =
            binding.kind === 'node'
              ? [binding.scene, ...binding.path]
              : binding.kind === 'clip'
                ? [binding.clip]
                : binding.kind === 'material'
                  ? [binding.sourceMaterial]
                  : [];
          if (
            (selectors.some((selector) => selector.occurrence !== undefined) ||
              (binding.kind === 'morph' && 'ordinal' in binding.target)) &&
            !binding.sourceRevision
          )
            context.addIssue({
              code: 'custom',
              path: ['modelBindings', index, 'sourceRevision'],
              message: 'Ordinal Model Bindings require a pinned source revision.',
            });
        }
      }),
  ),
  {
    constraints: [
      'Image Assets require a non-null imageMetadata object.',
      'Every non-image Asset requires imageMetadata to be null.',
      'Model Assets use .glb, .gltf, .vrm or .vrma sources; modelBindings are model-only and ordinal selectors require a pinned sourceRevision.',
      'Optional audioLoop is audio-only: integer milliseconds, 0 <= startMs < endMs, within cached preview.durationSeconds when present.',
      'Optional speechSidecar is audio-only and declares that speech/<asset-id>.json holds the timing tracks of this recording.',
      'Optional videoEncoding is video-only: quality override (low, medium, high, very-high, lossless) and maxResolution override (project, source, preset, or custom 1..8192).',
      'Optional videoSubtitles is video-only: unique locale associations referencing .srt or .vtt text Assets.',
      'Optional videoMarkers is video-only: named Playback Markers on the source timeline with unique non-reserved IDs (cannot be start or end).',
      'Optional videoMarkerOverrides is video-only: per-locale timing overrides for shared Playback Marker names.',
      'attachments is an optional collection of explicit Project-relative file relationships, not registered Assets.',
      'Each attachment has one purpose: distribution-notice, authoring-source, reference, or other; displayName is optional.',
      'Each Asset may associate a physical attachment path only once; paths must exclude local, generated, and VCS directories.',
    ],
  },
);

export type AssetData = Omit<z.infer<typeof assetDataSchema>, 'attachments'> & {
  attachments: AssetAttachment[];
};

type AssetImportMetadataBase = {
  projectRelativePath: string;
  aliases?: string[];
  mimeType?: string;
  extension?: string;
  byteSize?: number;
  contentHash?: string;
  importedAt?: string;
  originalName?: string;
  originalPath?: string;
  sampling?: ImageSampling;
};

export type AssetDataImportMetadata =
  | (AssetImportMetadataBase & {
      kind: 'image';
      imageMetadata: ImageAssetMetadata;
    })
  | (AssetImportMetadataBase & {
      kind: Exclude<AssetKind, 'image'>;
      imageMetadata: null;
    });

const imageExt = new Set(['.png', '.jpg', '.jpeg', '.webp', '.gif', '.bmp', '.svg']);
const fontExt = new Set(['.ttf', '.otf', '.woff', '.woff2']);
const audioExt = new Set(['.mp3', '.ogg', '.wav', '.flac', '.m4a']);
const videoExt = new Set(['.mp4', '.webm', '.mkv', '.mov', '.m4v']);
const textExt = new Set(['.txt', '.md', '.rml', '.rcss', '.css', '.srt', '.vtt']);
const dataExt = new Set(['.json', '.toml', '.yaml', '.yml', '.csv']);
const modelExt = new Set(['.glb', '.gltf', '.vrm', '.vrma']);

export function parseAssetData(value: unknown): AssetData | null {
  const parsed = assetDataSchema.safeParse(value);
  return parsed.success ? { ...parsed.data, attachments: parsed.data.attachments ?? [] } : null;
}

export function isAssetRecord(
  record: AuthoringRecordBase | undefined | null,
): record is AuthoringRecordBase & { data: AssetData } {
  return !!record && parseAssetData(record.data) !== null;
}

export function normalizeExtension(extensionOrFilename: string): string {
  const lower = extensionOrFilename.toLowerCase();
  const lastSlash = Math.max(lower.lastIndexOf('/'), lower.lastIndexOf('\\'));
  const basename = lower.slice(lastSlash + 1);
  const index = basename.lastIndexOf('.');
  if (index < 0) return lower.startsWith('.') ? lower : '';
  return basename.slice(index);
}

export function inferAssetKindFromExtension(extensionOrFilename: string): AssetKind {
  const extension = normalizeExtension(extensionOrFilename);
  if (imageExt.has(extension)) return 'image';
  if (fontExt.has(extension)) return 'font';
  if (audioExt.has(extension)) return 'audio';
  if (videoExt.has(extension)) return 'video';
  if (textExt.has(extension)) return 'text';
  if (dataExt.has(extension)) return 'data';
  if (modelExt.has(extension)) return 'model';
  return 'binary';
}

export function assetFolderForKind(kind: AssetKind): string {
  switch (kind) {
    case 'image':
      return 'assets/images';
    case 'font':
      return 'assets/fonts';
    case 'audio':
      return 'assets/audio';
    case 'video':
      return 'assets/video';
    case 'text':
      return 'assets/text';
    case 'data':
      return 'assets/data';
    case 'binary':
      return 'assets/binary';
    case 'model':
      return 'assets/models';
  }
}

export function defaultAssetIdFromFilename(filename: string): string {
  const basename = filename.split(/[\\/]/).pop() ?? filename;
  const withoutExtension = basename.replace(/\.[^.]*$/, '');
  const normalized = withoutExtension
    .normalize('NFKD')
    .replace(/[\u0300-\u036f]/g, '')
    .toLowerCase()
    .replace(/[^a-z0-9]+/g, '-')
    .replace(/^-+|-+$/g, '')
    .replace(/-{2,}/g, '-');
  return /^[a-z]/.test(normalized) ? normalized : `asset-${normalized || 'file'}`;
}

export function sanitizeAssetFilename(filename: string): string {
  const basename = filename.split(/[\\/]/).pop() ?? filename;
  const extensionIndex = basename.lastIndexOf('.');
  const hasExtension = extensionIndex > 0;
  const stem = hasExtension ? basename.slice(0, extensionIndex) : basename;
  const extension = hasExtension ? basename.slice(extensionIndex).toLowerCase() : '';
  return `${defaultAssetIdFromFilename(stem || filename)}${extension}`;
}

export function normalizeAssetAlias(alias: string): string {
  return alias.trim().replace(/\s+/g, '-');
}

export function validateAssetAlias(alias: string): string | null {
  if (!alias.trim()) return 'Alias is required.';
  if (!assetAliasPattern.test(alias)) {
    return 'Alias must start with a lowercase letter and contain lowercase letters, numbers, dots, underscores, or hyphens.';
  }
  return null;
}

export function isSafeProjectAssetPath(path: string): boolean {
  if (
    !path ||
    path.startsWith('/') ||
    path.startsWith('\\') ||
    path.includes(':') ||
    path.includes('\\')
  )
    return false;
  if (path.includes('//')) return false;
  const parts = path.split('/');
  return parts.every((part) => part.length > 0 && part !== '.' && part !== '..');
}

export function assetDataFromImportMetadata(metadata: AssetDataImportMetadata): AssetData {
  return {
    kind: metadata.kind,
    source: { type: 'project-file', path: metadata.projectRelativePath },
    attachments: [],
    aliases: metadata.aliases ?? [],
    ...(metadata.kind === 'image' ? { sampling: metadata.sampling ?? 'linear' } : {}),
    ...(metadata.mimeType ? { mimeType: metadata.mimeType } : {}),
    extension: metadata.extension,
    byteSize: metadata.byteSize,
    contentHash: metadata.contentHash,
    importedAt: metadata.importedAt,
    originalName: metadata.originalName,
    originalPath: metadata.originalPath,
    imageMetadata: metadata.imageMetadata,
    preview: metadata.contentHash ? { thumbnailRevision: metadata.contentHash } : undefined,
  };
}
