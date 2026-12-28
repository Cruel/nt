import { describe, expect, it } from 'vite-plus/test';
import {
  DEFAULT_VIDEO_MAX_RESOLUTION,
  DEFAULT_VIDEO_QUALITY,
  diagnoseVideoAssetTimelines,
  estimateVideoEncodedSizeRangeBytes,
  fitVideoDimensions,
  isAudibleStageVideoAsset,
  playVideoQualityModeSchema,
  projectSourceMarkerToClipTime,
  resolveEffectiveVideoEncoding,
  resolveVideoMarkersForLocale,
  resolveVideoMaxResolutionBounds,
  resolveWorkingVideoBounds,
  videoEncodingSettingsSchema,
  videoMaxResolutionSchema,
  videoQualityValues,
} from '../../shared/project-schema/authoring-video';
import {
  animationMarkerTime,
  DEFAULT_VIDEO_FILTERING,
  DEFAULT_VIDEO_TRANSPARENCY,
  validateAnimationData,
  validateVideoPlacementData,
  visualSchema,
} from '../../shared/project-schema/authoring-animations';
import { compiledVisualSchema } from '../../shared/project-schema/compiled-project';
import {
  PREPARED_MEDIA_SCHEMA,
  PREPARED_MEDIA_VERSION,
  preparedMediaManifestSchema,
} from '../../shared/prepared-media';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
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

  it('validates Video Asset Playback Markers and per-variant overrides', () => {
    const valid = assetDataSchema.safeParse({
      kind: 'video',
      source: { type: 'project-file', path: 'assets/video/intro.mp4' },
      imageMetadata: null,
      videoMarkers: [
        { id: 'cue-a', timeMs: 1000 },
        { id: 'cue-b', timeMs: 2500 },
      ],
      videoMarkerOverrides: [{ locale: 'pt', markers: [{ id: 'cue-b', timeMs: 2200 }] }],
    });
    expect(valid.success).toBe(true);

    expect(
      assetDataSchema.safeParse({
        kind: 'image',
        source: { type: 'project-file', path: 'assets/images/logo.png' },
        imageMetadata: { width: 64, height: 64, hasAlpha: false, orientation: 1 },
        videoMarkers: [{ id: 'cue-a', timeMs: 100 }],
      }).success,
    ).toBe(false);

    expect(
      assetDataSchema.safeParse({
        kind: 'video',
        source: { type: 'project-file', path: 'assets/video/intro.mp4' },
        imageMetadata: null,
        videoMarkers: [{ id: 'start', timeMs: 0 }],
      }).success,
    ).toBe(false);
    expect(
      assetDataSchema.safeParse({
        kind: 'video',
        source: { type: 'project-file', path: 'assets/video/intro.mp4' },
        imageMetadata: null,
        videoMarkers: [
          { id: 'cue-a', timeMs: 100 },
          { id: 'cue-a', timeMs: 200 },
        ],
      }).success,
    ).toBe(false);
  });

  it('resolves shared Playback Markers with locale inheritance, base fallback, and clip projection', () => {
    const baseMarkers = [
      { id: 'intro', timeMs: 500 },
      { id: 'beat', timeMs: 2000 },
    ];
    const overrides = [
      { locale: 'pt', markers: [{ id: 'beat', timeMs: 1800 }] },
      { locale: 'pt-BR', markers: [{ id: 'intro', timeMs: 650 }] },
    ];
    const localization = {
      sourceLocale: 'en',
      locales: {
        en: { parentLocale: null },
        pt: { parentLocale: null },
        'pt-BR': { parentLocale: 'pt' },
        ja: { parentLocale: null },
      },
    };

    expect(resolveVideoMarkersForLocale(baseMarkers, overrides, 'pt-BR', localization)).toEqual([
      { id: 'intro', timeMs: 650, baseTimeMs: 500, overridden: true, overrideLocale: 'pt-BR' },
      { id: 'beat', timeMs: 1800, baseTimeMs: 2000, overridden: true, overrideLocale: 'pt' },
    ]);

    expect(resolveVideoMarkersForLocale(baseMarkers, overrides, 'ja', localization)).toEqual([
      { id: 'intro', timeMs: 500, baseTimeMs: 500, overridden: false, overrideLocale: null },
      { id: 'beat', timeMs: 2000, baseTimeMs: 2000, overridden: false, overrideLocale: null },
    ]);

    expect(projectSourceMarkerToClipTime(2000, 1000, 3000)).toBe(1000);
    expect(projectSourceMarkerToClipTime(500, 1000, 3000)).toBeNull();
    expect(projectSourceMarkerToClipTime(3500, 1000, 3000)).toBeNull();

    // Animation motion preserves independent motion markers while inheriting shared Video Asset markers.
    const motion = {
      id: 'walk',
      kind: 'video' as const,
      video: { $ref: { collection: 'assets' as const, id: 'clip' } },
      sourceRange: { startMs: 1000, endMs: 3000 },
      markers: [{ id: 'local-step', timeMs: 250 }],
    };
    expect(animationMarkerTime(motion, 'local-step', baseMarkers)).toBe(250);
    expect(animationMarkerTime(motion, 'beat', baseMarkers)).toBe(1000);
    expect(animationMarkerTime(motion, 'intro', baseMarkers)).toBeNull();
  });

  it('diagnoses invalid timelines after shorter replacement and clears after repair or longer replacement', () => {
    const project = createAuthoringProject();
    project.localization.locales.pt = { supported: true, parentLocale: null, fontStack: null };
    project.assets.clip = {
      id: 'clip',
      label: 'Clip',
      data: {
        kind: 'video',
        source: { type: 'project-file', path: 'assets/video/clip.mp4' },
        aliases: [],
        imageMetadata: null,
        videoMarkers: [
          { id: 'cue-early', timeMs: 500 },
          { id: 'cue-late', timeMs: 4000 },
        ],
        videoMarkerOverrides: [
          {
            locale: 'pt',
            markers: [
              { id: 'cue-late', timeMs: 3500 },
              { id: 'orphan-cue', timeMs: 100 },
            ],
          },
        ],
      },
    };
    project.stages.stage1 = {
      id: 'stage1',
      label: 'Stage 1',
      data: {
        kind: 'stage',
        space: 'canvas-2d',
        nodes: [
          {
            id: 'hero-video',
            visual: {
              kind: 'video',
              video: { $ref: { collection: 'assets', id: 'clip' } },
              startMs: 500,
              endMs: 4500,
              autoplay: true,
              speed: 1,
              loop: true,
            },
          },
        ],
      },
    } as never;
    project.animations.anim1 = {
      id: 'anim1',
      label: 'Anim 1',
      data: {
        kind: 'animation',
        canvas: { width: 1280, height: 720 },
        defaultMotionId: 'play',
        motions: [
          {
            id: 'play',
            kind: 'video',
            video: { $ref: { collection: 'assets', id: 'clip' } },
            sourceRange: { startMs: 0, endMs: 4200 },
            markers: [{ id: 'motion-cue', timeMs: 1500 }],
          },
        ],
      },
    };

    const shorter = diagnoseVideoAssetTimelines(project as never, 'clip', { clip: 2000 });
    expect(shorter.map((d) => d.code)).toEqual(
      expect.arrayContaining([
        'video.marker.out_of_range',
        'video.marker_override.missing_base',
        'video.marker_override.out_of_range',
        'video.trim.out_of_range',
        'animation.video.source_range_out_of_range',
      ]),
    );

    project.assets.clip.data.videoMarkers = [
      { id: 'cue-early', timeMs: 500 },
      { id: 'cue-late', timeMs: 1800 },
    ];
    project.assets.clip.data.videoMarkerOverrides = [
      { locale: 'pt', markers: [{ id: 'cue-late', timeMs: 1700 }] },
    ];
    (
      project.stages.stage1.data as { nodes: { visual: { endMs: number } }[] }
    ).nodes[0]!.visual.endMs = 2000;
    (
      project.animations.anim1.data.motions[0] as { sourceRange: { endMs: number } }
    ).sourceRange.endMs = 2000;
    expect(diagnoseVideoAssetTimelines(project as never, 'clip', { clip: 2000 })).toEqual([]);
    expect(diagnoseVideoAssetTimelines(project as never, 'clip', { clip: 10000 })).toEqual([]);
    expect(validateAnimationData(project, 'anim1', project.animations.anim1.data)).toEqual([]);
  });

  it('plays the soundtrack only of a direct Video visual with an audio block', () => {
    const video = {
      kind: 'video',
      video: { $ref: { collection: 'assets', id: 'clip' } },
      startMs: 0,
      endMs: null,
      autoplay: true,
      speed: 1,
      loop: true,
    };
    const cone = { innerDegrees: 60, outerDegrees: 120, outerGain: 0 };
    for (const audio of [
      {},
      { volume: 0 },
      { mode: 'pan' },
      { volume: 0.5, mode: 'spatial', cone },
    ]) {
      const visual = { ...video, audio };
      expect(visualSchema.parse(visual)).toEqual(visual);
      expect(
        compiledVisualSchema.safeParse({ ...visual, video: { kind: 'asset', id: 'clip' } }).success,
      ).toBe(true);
    }
    for (const audio of [
      null,
      { volume: 1.1 },
      { mode: 'stereo' },
      { cone },
      { mode: 'pan', cone },
      { bus: 'music' },
    ])
      expect(visualSchema.safeParse({ ...video, audio }).success).toBe(false);
    expect(
      visualSchema.safeParse({
        kind: 'image',
        image: { $ref: { collection: 'assets', id: 'picture' } },
        audio: {},
      }).success,
    ).toBe(false);

    const project = createAuthoringProject() as unknown as {
      stages: Record<string, unknown>;
      localization: { assets: Record<string, unknown> };
    };
    const place = (visual: unknown) => {
      project.stages = {
        room: { data: { nodes: [{ id: 'cabinet', children: [{ id: 'tv', visual }] }] } },
      };
    };
    project.localization.assets = {
      fr: { clip: { asset: { $ref: { collection: 'assets', id: 'clip-fr' } } } },
    };
    place(video);
    expect(isAudibleStageVideoAsset(project as never, 'clip')).toBe(false);
    place({ ...video, audio: {} });
    expect(isAudibleStageVideoAsset(project as never, 'clip')).toBe(true);
    expect(isAudibleStageVideoAsset(project as never, 'clip-fr')).toBe(true);
    expect(isAudibleStageVideoAsset(project as never, 'other')).toBe(false);
  });

  it('supports sparse optional video transparency and filtering defaults plus external mask validation', () => {
    expect(DEFAULT_VIDEO_TRANSPARENCY).toEqual({ mode: 'auto' });
    expect(DEFAULT_VIDEO_FILTERING).toBe('linear');

    const sparseAuthored = visualSchema.parse({
      kind: 'video',
      video: { $ref: { collection: 'assets', id: 'clip' } },
      startMs: 0,
      endMs: null,
      autoplay: true,
      speed: 1,
      loop: true,
    });
    expect(sparseAuthored.kind).toBe('video');

    const compiledMasked = compiledVisualSchema.parse({
      kind: 'video',
      video: { kind: 'asset', id: 'clip' },
      startMs: 0,
      endMs: 2000,
      autoplay: true,
      speed: 1,
      loop: false,
      transparency: { mode: 'external-mask', mask: { kind: 'asset', id: 'mask-vid' } },
      filtering: 'nearest',
    });
    expect(compiledMasked.kind).toBe('video');

    const hashA = 'a'.repeat(64);
    const hashB = 'b'.repeat(64);
    expect(
      preparedMediaManifestSchema.safeParse({
        schema: PREPARED_MEDIA_SCHEMA,
        version: PREPARED_MEDIA_VERSION,
        videos: [
          {
            assetId: 'mask-vid',
            representation: 'opaque-vp9-webm',
            contentHash: hashA,
            browserVideo: {
              path: `assets/.prepared-media/${hashA}/opaque.webm`,
              width: 96,
              height: 64,
            },
            samples: [{ durationMs: 40 }],
            maskAlphaWebp: {
              contentHash: hashB,
              path: `assets/.prepared-media/${hashB}/alpha.webp`,
              width: 96,
              height: 64,
            },
          },
        ],
      }).success,
    ).toBe(true);

    expect(
      preparedMediaManifestSchema.safeParse({
        schema: PREPARED_MEDIA_SCHEMA,
        version: PREPARED_MEDIA_VERSION,
        videos: [
          {
            assetId: 'mask-vid',
            representation: 'opaque-vp9-webm',
            contentHash: hashA,
            browserVideo: {
              path: `assets/.prepared-media/${hashA}/opaque.webm`,
              width: 96,
              height: 64,
            },
            samples: [{ durationMs: 40 }],
            maskAlphaWebp: {
              contentHash: hashB,
              path: `assets/.prepared-media/${hashB}/alpha.webp`,
              width: 32,
              height: 32,
            },
          },
        ],
      }).success,
    ).toBe(false);

    const project = createAuthoringProject();
    project.assets.clip = {
      id: 'clip',
      label: 'Clip',
      data: {
        kind: 'video',
        source: { type: 'project-file', path: 'assets/video/clip.mp4' },
        aliases: [],
        imageMetadata: null,
        preview: { durationSeconds: 2.0 },
      },
    };
    project.assets.shortMask = {
      id: 'shortMask',
      label: 'Short Mask',
      data: {
        kind: 'video',
        source: { type: 'project-file', path: 'assets/video/short-mask.mp4' },
        aliases: [],
        imageMetadata: null,
        preview: { durationSeconds: 1.0 },
      },
    };
    project.assets.audioWrong = {
      id: 'audioWrong',
      label: 'Audio',
      data: {
        kind: 'audio',
        source: { type: 'project-file', path: 'assets/audio/test.ogg' },
        aliases: [],
        imageMetadata: null,
      },
    };

    expect(
      validateVideoPlacementData(
        project,
        {
          video: { $ref: { collection: 'assets', id: 'clip' } },
          startMs: 0,
          endMs: null,
          transparency: {
            mode: 'external-mask',
            mask: { $ref: { collection: 'assets', id: 'missing-mask' } },
          },
        },
        '/visual',
      ).map((d) => d.code),
    ).toEqual(['video.mask.asset-missing']);

    expect(
      validateVideoPlacementData(
        project,
        {
          video: { $ref: { collection: 'assets', id: 'clip' } },
          startMs: 0,
          endMs: null,
          transparency: {
            mode: 'external-mask',
            mask: { $ref: { collection: 'assets', id: 'audioWrong' } },
          },
        },
        '/visual',
      ).map((d) => d.code),
    ).toEqual(['video.mask.asset-kind']);

    expect(
      validateVideoPlacementData(
        project,
        {
          video: { $ref: { collection: 'assets', id: 'clip' } },
          startMs: 0,
          endMs: null,
          transparency: {
            mode: 'external-mask',
            mask: { $ref: { collection: 'assets', id: 'shortMask' } },
          },
        },
        '/visual',
      ).map((d) => d.code),
    ).toEqual(['video.mask.timeline-mismatch']);
  });
});
