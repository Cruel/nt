import { z } from 'zod';
import { nativeOperation } from './native-schema-operations';
import type { AuthoringRecordBase } from './authoring-project';
import { withSchemaDocumentation } from './schema-documentation';

export const assetKindValues = [
  'image',
  'font',
  'audio',
  'video',
  'text',
  'data',
  'binary',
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
      }),
  ),
  {
    constraints: [
      'Image Assets require a non-null imageMetadata object.',
      'Every non-image Asset requires imageMetadata to be null.',
      'Optional audioLoop is audio-only: integer milliseconds, 0 <= startMs < endMs, within cached preview.durationSeconds when present.',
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
const textExt = new Set(['.txt', '.md', '.rml', '.rcss', '.css']);
const dataExt = new Set(['.json', '.toml', '.yaml', '.yml', '.csv']);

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
    mimeType: metadata.mimeType,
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
