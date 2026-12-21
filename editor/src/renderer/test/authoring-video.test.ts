import { describe, expect, it } from 'vite-plus/test';
import {
  DEFAULT_VIDEO_MAX_RESOLUTION,
  DEFAULT_VIDEO_QUALITY,
  estimateVideoEncodedSizeRangeBytes,
  fitVideoDimensions,
  playVideoQualityModeSchema,
  resolveEffectiveVideoEncoding,
  resolveVideoMaxResolutionBounds,
  resolveWorkingVideoBounds,
  videoEncodingSettingsSchema,
  videoMaxResolutionSchema,
  videoQualityValues,
} from '../../shared/project-schema/authoring-video';
import { assetDataSchema } from '../../shared/project-schema/authoring-assets';
import { typedProjectSettingsSchema } from '../../shared/project-schema/authoring-project-settings';
import {
  defaultPlatformExportProfile,
  platformExportProfileSchema,
} from '../../shared/project-schema/platform-export-contracts';

describe('authoring-video settings and precedence', () => {
  it('defaults to High lossy quality and Project reference resolution', () => {
    const effective = resolveEffectiveVideoEncoding({
      referenceResolution: { width: 1920, height: 1080 },
      workingHeight: 720,
      sourceDimensions: { width: 3840, height: 2160 },
    });

    expect(effective.quality).toEqual({ value: DEFAULT_VIDEO_QUALITY, origin: 'default' });
    expect(effective.quality.value).toBe('high');
    expect(effective.maxResolution).toEqual({
      value: DEFAULT_VIDEO_MAX_RESOLUTION,
      origin: 'default',
    });
    expect(effective.distributionBounds).toEqual({ width: 1920, height: 1080 });
    expect(effective.distributionDimensions).toEqual({ width: 1920, height: 1080 });
    expect(effective.workingBounds).toEqual({ width: 1280, height: 720 });
    expect(effective.workingDimensions).toEqual({ width: 1280, height: 720 });
  });

  it('applies Project defaults and Asset overrides with explicit origin tracking', () => {
    const projectOnly = resolveEffectiveVideoEncoding({
      projectSettings: {
        quality: 'medium',
        maxResolution: { kind: 'preset', preset: '720p' },
      },
      referenceResolution: { width: 1920, height: 1080 },
      workingHeight: 1080,
      sourceDimensions: { width: 3840, height: 2160 },
    });
    expect(projectOnly.quality).toEqual({ value: 'medium', origin: 'project' });
    expect(projectOnly.maxResolution).toEqual({
      value: { kind: 'preset', preset: '720p' },
      origin: 'project',
    });
    expect(projectOnly.workingBounds).toEqual({ width: 1280, height: 720 });

    const assetOverride = resolveEffectiveVideoEncoding({
      projectSettings: {
        quality: 'medium',
        maxResolution: { kind: 'preset', preset: '720p' },
      },
      assetEncoding: {
        quality: 'lossless',
        maxResolution: { kind: 'custom', width: 640, height: 480 },
      },
      referenceResolution: { width: 1920, height: 1080 },
      workingHeight: 720,
      sourceDimensions: { width: 1920, height: 1080 },
    });
    expect(assetOverride.quality).toEqual({ value: 'lossless', origin: 'asset' });
    expect(assetOverride.maxResolution).toEqual({
      value: { kind: 'custom', width: 640, height: 480 },
      origin: 'asset',
    });
    // Working preview respects the smaller Asset bound (640x480) instead of upscaling to 720p.
    expect(assetOverride.workingBounds).toEqual({ width: 640, height: 480 });
    expect(assetOverride.distributionDimensions).toEqual({ width: 640, height: 360 });
    expect(assetOverride.workingDimensions).toEqual({ width: 640, height: 360 });
  });

  it('fits aspect ratio without stretching or upscaling smaller inputs', () => {
    expect(fitVideoDimensions({ width: 640, height: 360 }, { width: 1920, height: 1080 })).toEqual({
      width: 640,
      height: 360,
    });
    expect(
      fitVideoDimensions({ width: 2000, height: 1000 }, { width: 1000, height: 1000 }),
    ).toEqual({ width: 1000, height: 500 });
    expect(fitVideoDimensions({ width: 1080, height: 1920 }, { width: 1280, height: 720 })).toEqual(
      { width: 405, height: 720 },
    );
    expect(fitVideoDimensions({ width: 3840, height: 2160 }, null)).toEqual({
      width: 3840,
      height: 2160,
    });
  });

  it('resolves all resolution presets, source, project, and working ceiling clamping', () => {
    const ref = { width: 1600, height: 900 };
    expect(resolveVideoMaxResolutionBounds({ kind: 'project' }, ref)).toEqual(ref);
    expect(resolveVideoMaxResolutionBounds({ kind: 'source' }, ref)).toBeNull();
    expect(resolveVideoMaxResolutionBounds({ kind: 'preset', preset: '2160p' }, ref)).toEqual({
      width: 3840,
      height: 2160,
    });
    expect(resolveVideoMaxResolutionBounds({ kind: 'preset', preset: '480p' }, ref)).toEqual({
      width: 854,
      height: 480,
    });
    expect(resolveWorkingVideoBounds(null, 720)).toEqual({ width: 1280, height: 720 });
    expect(resolveWorkingVideoBounds({ width: 854, height: 480 }, 720)).toEqual({
      width: 854,
      height: 480,
    });
    expect(resolveWorkingVideoBounds({ width: 1920, height: 1080 }, 720)).toEqual({
      width: 1280,
      height: 720,
    });
  });

  it('round-trips valid project and video asset schemas and rejects invalid shapes', () => {
    for (const quality of videoQualityValues) {
      expect(videoEncodingSettingsSchema.parse({ quality })).toEqual({ quality });
    }
    expect(
      videoMaxResolutionSchema.safeParse({ kind: 'custom', width: 0, height: 720 }).success,
    ).toBe(false);
    expect(
      videoMaxResolutionSchema.safeParse({ kind: 'custom', width: 8193, height: 720 }).success,
    ).toBe(false);

    const parsedSettings = typedProjectSettingsSchema.parse({
      video: { quality: 'very-high', maxResolution: { kind: 'preset', preset: '1440p' } },
    });
    expect(parsedSettings.video).toEqual({
      quality: 'very-high',
      maxResolution: { kind: 'preset', preset: '1440p' },
    });

    const videoAsset = assetDataSchema.safeParse({
      kind: 'video',
      source: { type: 'project-file', path: 'assets/video/clip.mp4' },
      imageMetadata: null,
      videoEncoding: { quality: 'lossless', maxResolution: { kind: 'source' } },
    });
    expect(videoAsset.success).toBe(true);

    const nonVideoAsset = assetDataSchema.safeParse({
      kind: 'image',
      source: { type: 'project-file', path: 'assets/images/logo.png' },
      imageMetadata: { width: 64, height: 64, hasAlpha: false, orientation: 1 },
      videoEncoding: { quality: 'low' },
    });
    expect(nonVideoAsset.success).toBe(false);
  });

  it('applies platform overrides after Project and Asset settings with platform origin', () => {
    const effective = resolveEffectiveVideoEncoding({
      projectSettings: {
        quality: 'medium',
        maxResolution: { kind: 'preset', preset: '1080p' },
      },
      assetEncoding: {
        quality: 'very-high',
        maxResolution: { kind: 'preset', preset: '1440p' },
      },
      platformEncoding: {
        quality: 'low',
      },
      referenceResolution: { width: 1920, height: 1080 },
      workingHeight: 720,
      sourceDimensions: { width: 3840, height: 2160 },
    });

    expect(effective.quality).toEqual({ value: 'low', origin: 'platform' });
    expect(effective.maxResolution).toEqual({
      value: { kind: 'preset', preset: '1440p' },
      origin: 'asset',
    });
    expect(effective.distributionDimensions).toEqual({ width: 2560, height: 1440 });

    const platformResolution = resolveEffectiveVideoEncoding({
      projectSettings: { quality: 'high' },
      assetEncoding: { maxResolution: { kind: 'source' } },
      platformEncoding: { maxResolution: { kind: 'preset', preset: '720p' } },
      referenceResolution: { width: 1920, height: 1080 },
      workingHeight: 720,
      sourceDimensions: { width: 3840, height: 2160 },
    });
    expect(platformResolution.quality).toEqual({ value: 'high', origin: 'project' });
    expect(platformResolution.maxResolution).toEqual({
      value: { kind: 'preset', preset: '720p' },
      origin: 'platform',
    });
    expect(platformResolution.distributionDimensions).toEqual({ width: 1280, height: 720 });
  });

  it('round-trips platform export profile video overrides and play quality mode', () => {
    const webProfile = defaultPlatformExportProfile('web');
    const withVideo = platformExportProfileSchema.parse({
      ...webProfile,
      video: { quality: 'medium', maxResolution: { kind: 'preset', preset: '720p' } },
    });
    expect(withVideo.video).toEqual({
      quality: 'medium',
      maxResolution: { kind: 'preset', preset: '720p' },
    });
    expect(playVideoQualityModeSchema.parse('editor')).toBe('editor');
    expect(playVideoQualityModeSchema.parse('export')).toBe('export');
    expect(playVideoQualityModeSchema.safeParse('invalid').success).toBe(false);
  });

  it('produces monotonic rough heuristic size ranges and returns null for unknown inputs', () => {
    expect(
      estimateVideoEncodedSizeRangeBytes({ dimensions: null, durationMs: 5000, quality: 'high' }),
    ).toBeNull();
    expect(
      estimateVideoEncodedSizeRangeBytes({
        dimensions: { width: 1920, height: 1080 },
        durationMs: 0,
        quality: 'high',
      }),
    ).toBeNull();

    const low = estimateVideoEncodedSizeRangeBytes({
      dimensions: { width: 1920, height: 1080 },
      durationMs: 10_000,
      quality: 'low',
    })!;
    const high = estimateVideoEncodedSizeRangeBytes({
      dimensions: { width: 1920, height: 1080 },
      durationMs: 10_000,
      quality: 'high',
    })!;
    const lossless = estimateVideoEncodedSizeRangeBytes({
      dimensions: { width: 1920, height: 1080 },
      durationMs: 10_000,
      quality: 'lossless',
    })!;
    expect(low.minBytes).toBeGreaterThan(0);
    expect(low.maxBytes).toBeGreaterThan(low.minBytes * 3);
    expect(high.minBytes).toBeGreaterThan(low.minBytes);
    expect(lossless.maxBytes).toBeGreaterThan(high.maxBytes);
  });
});
