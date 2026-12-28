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
    width: z.number().int().positive().max(8192),
    height: z.number().int().positive().max(8192),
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
  width: z.number().int().positive().max(8192).optional(),
  height: z.number().int().positive().max(8192).optional(),
  contentHash: z
    .string()
    .regex(/^[0-9a-f]{64}$/u)
    .optional(),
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
    width: z.number().int().positive().max(8192),
    height: z.number().int().positive().max(8192),
  }),
  frameDurationsMs: z.array(z.number().int().positive()).min(1),
  alphaWebp: strict({
    sourcePath: z.string().min(1),
    projectRelativePath: z.string().min(1),
    contentHash: z.string().regex(/^[0-9a-f]{64}$/u),
    byteSize: z.number().int().positive(),
    width: z.number().int().positive().max(8192),
    height: z.number().int().positive().max(8192),
  }).optional(),
});

export function preparedVideoPackagePath(contentHash: string): string {
  return `assets/.prepared-media/${contentHash}/opaque.webm`;
}

export function preparedVideoAlphaPackagePath(contentHash: string): string {
  return `assets/.prepared-media/${contentHash}/alpha.webp`;
}

export function preparedVideoAudioPackagePath(contentHash: string): string {
  return `assets/.prepared-media/${contentHash}/audio.flac`;
}

export function preparedVideoSubtitlePackagePath(contentHash: string): string {
  return `assets/.prepared-media/${contentHash}/subtitles.json`;
}

export const preparedMediaManifestSchema = strict({
  schema: z.literal(PREPARED_MEDIA_SCHEMA),
  version: z.literal(PREPARED_MEDIA_VERSION),
  videos: z.array(
    strict({
      assetId: z.string().min(1),
      representation: z.literal('opaque-vp9-webm'),
      contentHash: z.string().regex(/^[0-9a-f]{64}$/u),
      browserVideo: strict({
        path: z.string().min(1),
        width: z.number().int().positive().max(8192),
        height: z.number().int().positive().max(8192),
      }),
      samples: z.array(strict({ durationMs: z.number().int().positive() })).min(1),
      alphaWebp: strict({
        contentHash: z.string().regex(/^[0-9a-f]{64}$/u),
        path: z.string().min(1),
        width: z.number().int().positive().max(8192),
        height: z.number().int().positive().max(8192),
      }).optional(),
      maskAlphaWebp: strict({
        contentHash: z.string().regex(/^[0-9a-f]{64}$/u),
        path: z.string().min(1),
        width: z.number().int().positive().max(8192),
        height: z.number().int().positive().max(8192),
      }).optional(),
      cinematicAudio: strict({
        contentHash: z.string().regex(/^[0-9a-f]{64}$/u),
        path: z.string().min(1),
        durationMs: z.number().int().positive(),
      })
        .nullable()
        .optional(),
      cinematicSubtitles: z
        .array(
          strict({
            locale: z.string().min(1),
            contentHash: z.string().regex(/^[0-9a-f]{64}$/u),
            path: z.string().min(1),
            format: z.enum(['srt', 'webvtt']),
            cueCount: z.number().int().nonnegative(),
          }),
        )
        .optional(),
    }).superRefine((video, ctx) => {
      if (video.browserVideo.path !== preparedVideoPackagePath(video.contentHash)) {
        ctx.addIssue({
          code: 'custom',
          path: ['browserVideo', 'path'],
          message: 'Browser video path must match the content-addressed private WebM layout.',
        });
      }
      if (
        video.alphaWebp &&
        video.alphaWebp.path !== preparedVideoAlphaPackagePath(video.alphaWebp.contentHash)
      ) {
        ctx.addIssue({
          code: 'custom',
          path: ['alphaWebp', 'path'],
          message: 'Video alpha path must match its content-addressed private WebP layout.',
        });
      }
      if (
        video.alphaWebp &&
        (video.alphaWebp.width !== video.browserVideo.width ||
          video.alphaWebp.height !== video.browserVideo.height)
      ) {
        ctx.addIssue({
          code: 'custom',
          path: ['alphaWebp'],
          message: 'Video alpha dimensions must match the prepared browser video dimensions.',
        });
      }
      if (
        video.maskAlphaWebp &&
        video.maskAlphaWebp.path !== preparedVideoAlphaPackagePath(video.maskAlphaWebp.contentHash)
      ) {
        ctx.addIssue({
          code: 'custom',
          path: ['maskAlphaWebp', 'path'],
          message: 'Video mask alpha path must match its content-addressed private WebP layout.',
        });
      }
      if (
        video.maskAlphaWebp &&
        (video.maskAlphaWebp.width !== video.browserVideo.width ||
          video.maskAlphaWebp.height !== video.browserVideo.height)
      ) {
        ctx.addIssue({
          code: 'custom',
          path: ['maskAlphaWebp'],
          message: 'Video mask alpha dimensions must match the prepared browser video dimensions.',
        });
      }
      if (
        video.cinematicAudio &&
        video.cinematicAudio.path !==
          preparedVideoAudioPackagePath(video.cinematicAudio.contentHash)
      ) {
        ctx.addIssue({
          code: 'custom',
          path: ['cinematicAudio', 'path'],
          message: 'Cinematic audio path must match its content-addressed private FLAC layout.',
        });
      }
      if (video.cinematicSubtitles) {
        const seenLocales = new Set<string>();
        video.cinematicSubtitles.forEach((track, index) => {
          if (seenLocales.has(track.locale)) {
            ctx.addIssue({
              code: 'custom',
              path: ['cinematicSubtitles', index, 'locale'],
              message: `Duplicate cinematic subtitle locale '${track.locale}'.`,
            });
          }
          seenLocales.add(track.locale);
          if (track.path !== preparedVideoSubtitlePackagePath(track.contentHash)) {
            ctx.addIssue({
              code: 'custom',
              path: ['cinematicSubtitles', index, 'path'],
              message:
                'Cinematic subtitle path must match its content-addressed private JSON layout.',
            });
          }
        });
      }
    }),
  ),
});
export type PreparedMediaManifest = z.infer<typeof preparedMediaManifestSchema>;
