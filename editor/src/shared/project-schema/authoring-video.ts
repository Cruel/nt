import { z } from 'zod';

const strict = <T extends z.ZodRawShape>(shape: T) => z.object(shape).strict();

export const VIDEO_MAX_RESOLUTION_DIMENSION = 8192;
export const VIDEO_SETTINGS_DEBOUNCE_MS = 350;

export const videoQualityValues = ['low', 'medium', 'high', 'very-high', 'lossless'] as const;
export type VideoQuality = (typeof videoQualityValues)[number];
export const DEFAULT_VIDEO_QUALITY: VideoQuality = 'high';

export const videoQualitySchema = z.enum(videoQualityValues);

export const videoMaxResolutionPresetValues = ['2160p', '1440p', '1080p', '720p', '480p'] as const;
export type VideoMaxResolutionPreset = (typeof videoMaxResolutionPresetValues)[number];

export interface VideoBounds {
  width: number;
  height: number;
}

export const VIDEO_MAX_RESOLUTION_PRESET_BOUNDS: Readonly<
  Record<VideoMaxResolutionPreset, VideoBounds>
> = Object.freeze({
  '2160p': Object.freeze({ width: 3840, height: 2160 }),
  '1440p': Object.freeze({ width: 2560, height: 1440 }),
  '1080p': Object.freeze({ width: 1920, height: 1080 }),
  '720p': Object.freeze({ width: 1280, height: 720 }),
  '480p': Object.freeze({ width: 854, height: 480 }),
});

export const videoMaxResolutionSchema = z.discriminatedUnion('kind', [
  strict({ kind: z.literal('project') }),
  strict({ kind: z.literal('source') }),
  strict({
    kind: z.literal('preset'),
    preset: z.enum(videoMaxResolutionPresetValues),
  }),
  strict({
    kind: z.literal('custom'),
    width: z.number().int().positive().max(VIDEO_MAX_RESOLUTION_DIMENSION),
    height: z.number().int().positive().max(VIDEO_MAX_RESOLUTION_DIMENSION),
  }),
]);
export type VideoMaxResolution = z.infer<typeof videoMaxResolutionSchema>;

export const DEFAULT_VIDEO_MAX_RESOLUTION: VideoMaxResolution = Object.freeze({ kind: 'project' });

export const videoEncodingSettingsSchema = strict({
  quality: videoQualitySchema.optional(),
  maxResolution: videoMaxResolutionSchema.optional(),
});
export type VideoEncodingSettings = z.infer<typeof videoEncodingSettingsSchema>;
export type ProjectVideoSettings = VideoEncodingSettings;

export const DEFAULT_PROJECT_VIDEO_SETTINGS: ProjectVideoSettings = Object.freeze({});

export type VideoSettingOrigin = 'default' | 'project' | 'asset';

export interface EffectiveVideoSetting<T> {
  value: T;
  origin: VideoSettingOrigin;
}

export interface EffectiveVideoEncoding {
  quality: EffectiveVideoSetting<VideoQuality>;
  maxResolution: EffectiveVideoSetting<VideoMaxResolution>;
  /** Effective distribution bounding box, or null when set to source size. */
  distributionBounds: VideoBounds | null;
  /** Effective working preview bounding box after applying the local editor ceiling. */
  workingBounds: VideoBounds;
  /** Fitted distribution dimensions when source dimensions are known. */
  distributionDimensions: VideoBounds | null;
  /** Fitted working preview dimensions when source dimensions are known. */
  workingDimensions: VideoBounds | null;
}

export function workingCeilingBoundsForHeight(workingHeight: number): VideoBounds {
  const height = Math.max(2, Math.min(VIDEO_MAX_RESOLUTION_DIMENSION, Math.trunc(workingHeight)));
  const width = Math.max(
    2,
    Math.min(VIDEO_MAX_RESOLUTION_DIMENSION, Math.trunc((height * 16) / 9)),
  );
  return { width, height };
}

export function resolveVideoMaxResolutionBounds(
  maxResolution: VideoMaxResolution,
  referenceResolution: VideoBounds,
): VideoBounds | null {
  switch (maxResolution.kind) {
    case 'source':
      return null;
    case 'project':
      return {
        width: Math.max(
          1,
          Math.min(VIDEO_MAX_RESOLUTION_DIMENSION, Math.trunc(referenceResolution.width)),
        ),
        height: Math.max(
          1,
          Math.min(VIDEO_MAX_RESOLUTION_DIMENSION, Math.trunc(referenceResolution.height)),
        ),
      };
    case 'preset':
      return { ...VIDEO_MAX_RESOLUTION_PRESET_BOUNDS[maxResolution.preset] };
    case 'custom':
      return {
        width: Math.max(
          1,
          Math.min(VIDEO_MAX_RESOLUTION_DIMENSION, Math.trunc(maxResolution.width)),
        ),
        height: Math.max(
          1,
          Math.min(VIDEO_MAX_RESOLUTION_DIMENSION, Math.trunc(maxResolution.height)),
        ),
      };
  }
}

export function resolveWorkingVideoBounds(
  distributionBounds: VideoBounds | null,
  workingHeight: number,
): VideoBounds {
  const ceiling = workingCeilingBoundsForHeight(workingHeight);
  if (!distributionBounds) return ceiling;
  return {
    width: Math.min(distributionBounds.width, ceiling.width),
    height: Math.min(distributionBounds.height, ceiling.height),
  };
}

export function fitVideoDimensions(source: VideoBounds, bounds: VideoBounds | null): VideoBounds {
  const sourceWidth = Math.max(1, Math.trunc(source.width));
  const sourceHeight = Math.max(1, Math.trunc(source.height));
  if (!bounds) {
    return {
      width: Math.min(VIDEO_MAX_RESOLUTION_DIMENSION, sourceWidth),
      height: Math.min(VIDEO_MAX_RESOLUTION_DIMENSION, sourceHeight),
    };
  }
  const maxWidth = Math.max(1, Math.min(VIDEO_MAX_RESOLUTION_DIMENSION, Math.trunc(bounds.width)));
  const maxHeight = Math.max(
    1,
    Math.min(VIDEO_MAX_RESOLUTION_DIMENSION, Math.trunc(bounds.height)),
  );
  const ratio = Math.min(1, maxWidth / sourceWidth, maxHeight / sourceHeight);
  return {
    width: Math.max(1, Math.round(sourceWidth * ratio)),
    height: Math.max(1, Math.round(sourceHeight * ratio)),
  };
}

export function resolveEffectiveVideoEncoding(options: {
  projectSettings?: ProjectVideoSettings;
  assetEncoding?: VideoEncodingSettings;
  referenceResolution: VideoBounds;
  workingHeight: number;
  sourceDimensions?: VideoBounds | null;
}): EffectiveVideoEncoding {
  const quality: EffectiveVideoSetting<VideoQuality> = options.assetEncoding?.quality
    ? { value: options.assetEncoding.quality, origin: 'asset' }
    : options.projectSettings?.quality
      ? { value: options.projectSettings.quality, origin: 'project' }
      : { value: DEFAULT_VIDEO_QUALITY, origin: 'default' };

  const maxResolution: EffectiveVideoSetting<VideoMaxResolution> = options.assetEncoding
    ?.maxResolution
    ? { value: options.assetEncoding.maxResolution, origin: 'asset' }
    : options.projectSettings?.maxResolution
      ? { value: options.projectSettings.maxResolution, origin: 'project' }
      : { value: DEFAULT_VIDEO_MAX_RESOLUTION, origin: 'default' };

  const distributionBounds = resolveVideoMaxResolutionBounds(
    maxResolution.value,
    options.referenceResolution,
  );
  const workingBounds = resolveWorkingVideoBounds(distributionBounds, options.workingHeight);
  const distributionDimensions = options.sourceDimensions
    ? fitVideoDimensions(options.sourceDimensions, distributionBounds)
    : null;
  const workingDimensions = options.sourceDimensions
    ? fitVideoDimensions(options.sourceDimensions, workingBounds)
    : null;

  return {
    quality,
    maxResolution,
    distributionBounds,
    workingBounds,
    distributionDimensions,
    workingDimensions,
  };
}

export function workingVideoBoundsKey(bounds: VideoBounds): string {
  return `${bounds.width}x${bounds.height}`;
}

export function isSameVideoEncodingSettings(
  left: VideoEncodingSettings | undefined,
  right: VideoEncodingSettings | undefined,
): boolean {
  return JSON.stringify(left ?? {}) === JSON.stringify(right ?? {});
}
