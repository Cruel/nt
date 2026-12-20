import { z } from 'zod';

export const BYTES_PER_MIB = 1024 * 1024;
export const DEFAULT_VIDEO_CACHE_MAX_MB = 2048;
export const MIN_VIDEO_CACHE_MAX_MB = 64;
export const MAX_VIDEO_CACHE_MAX_MB = 65_536;

export const DEFAULT_VIDEO_CACHE_MAX_BYTES = DEFAULT_VIDEO_CACHE_MAX_MB * BYTES_PER_MIB;
export const MIN_VIDEO_CACHE_MAX_BYTES = MIN_VIDEO_CACHE_MAX_MB * BYTES_PER_MIB;
export const MAX_VIDEO_CACHE_MAX_BYTES = MAX_VIDEO_CACHE_MAX_MB * BYTES_PER_MIB;

export interface VideoCachePreferences {
  workingHeight: number;
  maxBytes: number;
}

export const DEFAULT_VIDEO_CACHE_PREFERENCES: VideoCachePreferences = {
  workingHeight: 720,
  maxBytes: DEFAULT_VIDEO_CACHE_MAX_BYTES,
};

export function clampVideoCacheMaxBytes(value: number): number {
  if (!Number.isFinite(value)) return DEFAULT_VIDEO_CACHE_MAX_BYTES;
  const rounded = Math.trunc(value);
  return Math.max(MIN_VIDEO_CACHE_MAX_BYTES, Math.min(MAX_VIDEO_CACHE_MAX_BYTES, rounded));
}

export function normalizeVideoCachePreferences(value: unknown): VideoCachePreferences {
  const candidate =
    value && typeof value === 'object' ? (value as Partial<VideoCachePreferences>) : {};
  return {
    workingHeight: [480, 720, 1080, 1440, 2160].includes(candidate.workingHeight ?? 0)
      ? candidate.workingHeight!
      : 720,
    maxBytes:
      typeof candidate.maxBytes === 'number'
        ? clampVideoCacheMaxBytes(candidate.maxBytes)
        : DEFAULT_VIDEO_CACHE_MAX_BYTES,
  };
}

export function videoCacheMaxBytesToMb(bytes: number): number {
  return Math.round(clampVideoCacheMaxBytes(bytes) / BYTES_PER_MIB);
}

export function videoCacheMbToMaxBytes(megabytes: number): number {
  if (!Number.isFinite(megabytes)) return DEFAULT_VIDEO_CACHE_MAX_BYTES;
  return clampVideoCacheMaxBytes(Math.round(megabytes) * BYTES_PER_MIB);
}

const nonNegativeSafeInt = z.number().int().nonnegative().safe();

export const preparedMediaCacheStatsSchema = z
  .object({
    budgetBytes: nonNegativeSafeInt,
    totalBytes: nonNegativeSafeInt,
    retainedBytes: nonNegativeSafeInt,
    freedBytes: nonNegativeSafeInt,
    leasedBytes: nonNegativeSafeInt,
    inFlightBytes: nonNegativeSafeInt,
    obsoleteBytes: nonNegativeSafeInt,
    overshootBytes: nonNegativeSafeInt,
    overshoot: z.boolean(),
    totalEntries: nonNegativeSafeInt,
    retainedEntries: nonNegativeSafeInt,
    evictedEntries: nonNegativeSafeInt,
    evictedObsoleteEntries: nonNegativeSafeInt,
    protectedLeasedEntries: nonNegativeSafeInt,
    protectedInFlightEntries: nonNegativeSafeInt,
    deferredReclaimEntries: nonNegativeSafeInt,
  })
  .strict();

export type PreparedMediaCacheStats = z.infer<typeof preparedMediaCacheStatsSchema>;

export const videoCacheOperationResultSchema = z.discriminatedUnion('ok', [
  z
    .object({
      ok: z.literal(true),
      stats: preparedMediaCacheStatsSchema,
    })
    .strict(),
  z
    .object({
      ok: z.literal(false),
      message: z.string(),
    })
    .strict(),
]);

export type VideoCacheOperationResult = z.infer<typeof videoCacheOperationResultSchema>;
