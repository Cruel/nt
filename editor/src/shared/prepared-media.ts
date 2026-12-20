import { z } from 'zod';
import { videoFrameSamplingSchema } from './project-schema/authoring-animations';

const strict = <T extends z.ZodRawShape>(shape: T) => z.object(shape).strict();

export const PREPARED_MEDIA_MANIFEST_PATH = 'assets/.prepared-media/manifest.json';
export const PREPARED_MEDIA_SCHEMA = 'noveltea.private.prepared-media';
export const PREPARED_MEDIA_VERSION = 1;
export {
  type VideoFrameSampling,
  type VideoSourceTimingRequest,
  type VideoSourceTimingResult,
  type OpaqueVideoPreparationRequest,
  type OpaqueVideoPreparationResult,
} from './prepared-media-contracts';

export const opaqueVideoPreparationRequestSchema = strict({
  animationId: z.string().min(1).max(1024),
  motionId: z.string().min(1).max(1024),
  assetId: z.string().min(1).max(1024),
  sourcePath: z
    .string()
    .min(1)
    .max(16_384)
    .refine(
      (value) =>
        !value.startsWith('/') &&
        !value.includes('\\') &&
        !value.includes(':') &&
        value.split('/').every((part) => part.length > 0 && part !== '.' && part !== '..'),
    ),
  canvas: strict({
    width: z.number().int().positive().max(10_000),
    height: z.number().int().positive().max(10_000),
  }),
  sourceRange: strict({
    startMs: z.number().int().nonnegative().safe(),
    endMs: z.number().int().positive().safe(),
  })
    .refine((range) => range.endMs > range.startMs)
    .optional(),
  frameSampling: videoFrameSamplingSchema.optional(),
});

export const videoSourceTimingRequestSchema = opaqueVideoPreparationRequestSchema.pick({
  assetId: true,
  sourcePath: true,
  sourceRange: true,
});

export const videoSourceTimingResultSchema = strict({
  sampleTimesMs: z.array(z.number().finite().nonnegative()).min(1).max(65_536),
  endpointMs: z.number().int().positive(),
});

export const opaqueVideoPreparationResultSchema = strict({
  contentHash: z.string().regex(/^[0-9a-f]{64}$/u),
  hadAudio: z.boolean(),
  reducedColorPrecision: z.boolean(),
  browserVideo: strict({
    sourcePath: z.string().min(1),
    projectRelativePath: z.string().min(1),
    contentHash: z.string().regex(/^[0-9a-f]{64}$/u),
    byteSize: z.number().int().positive(),
    width: z.number().int().positive().max(10_000),
    height: z.number().int().positive().max(10_000),
  }),
  frameDurationsMs: z.array(z.number().int().positive()).min(1),
  alphaWebp: strict({
    sourcePath: z.string().min(1),
    projectRelativePath: z.string().min(1),
    contentHash: z.string().regex(/^[0-9a-f]{64}$/u),
    byteSize: z.number().int().positive(),
    width: z.number().int().positive().max(10_000),
    height: z.number().int().positive().max(10_000),
  }).optional(),
});

export function preparedVideoPackagePath(contentHash: string): string {
  return `assets/.prepared-media/${contentHash}/opaque.webm`;
}

export function preparedVideoAlphaPackagePath(contentHash: string): string {
  return `assets/.prepared-media/${contentHash}/alpha.webp`;
}

export const preparedMediaManifestSchema = strict({
  schema: z.literal(PREPARED_MEDIA_SCHEMA),
  version: z.literal(PREPARED_MEDIA_VERSION),
  motions: z.array(
    strict({
      animationId: z.string().min(1),
      motionId: z.string().min(1),
      representation: z.literal('opaque-vp9-webm'),
      contentHash: z.string().regex(/^[0-9a-f]{64}$/u),
      browserVideo: strict({
        path: z.string().min(1),
        width: z.number().int().positive().max(10_000),
        height: z.number().int().positive().max(10_000),
      }),
      frames: z.array(strict({ durationMs: z.number().int().positive() })).min(1),
      alphaWebp: strict({ path: z.string().min(1) }).optional(),
    }).superRefine((motion, ctx) => {
      if (motion.browserVideo.path !== preparedVideoPackagePath(motion.contentHash)) {
        ctx.addIssue({
          code: 'custom',
          path: ['browserVideo', 'path'],
          message: 'Browser video path must match the content-addressed private WebM layout.',
        });
      }
      if (
        motion.alphaWebp &&
        motion.alphaWebp.path !== preparedVideoAlphaPackagePath(motion.contentHash)
      ) {
        ctx.addIssue({
          code: 'custom',
          path: ['alphaWebp', 'path'],
          message: 'Video alpha path must match the content-addressed private WebP sidecar layout.',
        });
      }
    }),
  ),
});
export type PreparedMediaManifest = z.infer<typeof preparedMediaManifestSchema>;
