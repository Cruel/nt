import { z } from 'zod';
import { nativeOperation } from './native-schema-operations';
import { withSchemaDocumentation } from './schema-documentation';
import { entityIdSchema } from './authoring-common';
import { animationRefSchema, assetRefSchema } from './authoring-flow';
import { parseAssetData } from './authoring-assets';
import { stageVideoAudioSchema } from './authoring-audio';
import type { AuthoringProject } from './authoring-project';
import type { ProjectValidationDiagnosticLike } from './project-diagnostic-projection';

const strict = <T extends z.ZodRawShape>(shape: T) => z.object(shape).strict();

export const animationCanvasSchema = withSchemaDocumentation(
  strict({
    width: z.number().int().positive().max(8192),
    height: z.number().int().positive().max(8192),
  }),
  {
    name: 'AnimationCanvas',
    notes: [
      'The logical canvas is stable across every motion and frame. Source image dimensions do not change world placement.',
    ],
  },
);

export const spriteAnimationFrameSchema = strict({
  image: assetRefSchema,
  durationMs: z.number().int().positive(),
});

export const motionPlaybackPolicySchema = nativeOperation(
  'animation.loop-range',
  strict({
    repeat: z.enum(['once', 'loop']),
    rate: z.number().finite().positive(),
    clock: z.enum(['gameplay', 'unscaled-presentation']),
    initialMarker: entityIdSchema.nullable(),
    loopRange: strict({ start: entityIdSchema, end: entityIdSchema }).optional(),
  }).refine((policy) => !policy.loopRange || policy.repeat === 'loop', {
    message: 'A loop range requires loop playback.',
    path: ['loopRange'],
  }),
);
export const animationMarkerSchema = strict({
  id: entityIdSchema,
  timeMs: z.number().int().nonnegative(),
});

export const spriteAnimationMotionSchema = strict({
  id: entityIdSchema,
  kind: z.literal('sprite-sequence'),
  frames: z.array(spriteAnimationFrameSchema),
  markers: z.array(animationMarkerSchema),
});

export const videoAnimationSourceRangeSchema = nativeOperation(
  'animation.source-range',
  strict({
    startMs: z.number().int().nonnegative(),
    endMs: z.number().int().positive(),
  }).refine((range) => range.endMs > range.startMs, {
    message: 'Video source range end must be after its start.',
    path: ['endMs'],
  }),
);

export const videoFrameSamplingSchema = z.discriminatedUnion('mode', [
  strict({ mode: z.literal('source') }),
  strict({
    mode: z.literal('target-fps'),
    fps: strict({
      numerator: z.number().int().positive().safe(),
      denominator: z.number().int().positive().safe(),
    }),
  }),
  strict({ mode: z.literal('retain-percent'), percent: z.number().int().min(1).max(100) }),
]);

export const videoAnimationMotionSchema = strict({
  id: entityIdSchema,
  kind: z.literal('video'),
  video: assetRefSchema,
  sourceRange: videoAnimationSourceRangeSchema.optional(),
  frameSampling: videoFrameSamplingSchema.optional(),
  markers: z.array(animationMarkerSchema),
});

export const animationMotionSchema = z.discriminatedUnion('kind', [
  spriteAnimationMotionSchema,
  videoAnimationMotionSchema,
]);

export const animationDataSchema = withSchemaDocumentation(
  strict({
    kind: z.literal('animation'),
    canvas: animationCanvasSchema,
    defaultMotionId: entityIdSchema,
    motions: z.array(animationMotionSchema).min(1),
  }),
  {
    name: 'Animation',
    notes: [
      'Animation is immutable reusable raster presentation content. Playback phase belongs to presentation realization, not this resource.',
      'Motion IDs are scoped to the Animation. Sprite frames name Image Assets with explicit positive durations; video motions name semantic Video Assets and may select an in/out source range.',
    ],
  },
);

export const rasterVisualSchema = z.discriminatedUnion('kind', [
  strict({ kind: z.literal('image'), image: assetRefSchema }),
  strict({
    kind: z.literal('animation'),
    animation: animationRefSchema,
    motionId: entityIdSchema.nullable().default(null),
    playback: motionPlaybackPolicySchema.nullable(),
  }),
]);

export const videoTransparencySchema = z.discriminatedUnion('mode', [
  strict({ mode: z.literal('auto') }),
  strict({ mode: z.literal('opaque') }),
  strict({
    mode: z.literal('external-mask'),
    mask: assetRefSchema,
  }),
]);

export const videoFilteringSchema = z.enum(['linear', 'nearest']);

export type VideoTransparency = z.infer<typeof videoTransparencySchema>;
export type VideoFiltering = z.infer<typeof videoFilteringSchema>;

export const DEFAULT_VIDEO_TRANSPARENCY: VideoTransparency = Object.freeze({ mode: 'auto' });
export const DEFAULT_VIDEO_FILTERING: VideoFiltering = 'linear';

export const VIDEO_MASK_DURATION_TOLERANCE_MS = 34;

export const videoPlacementFields = {
  startMs: z.number().int().nonnegative(),
  endMs: z.number().int().positive().nullable(),
  autoplay: z.boolean(),
  speed: z.number().finite().positive(),
  loop: z.boolean(),
  transparency: videoTransparencySchema.optional(),
  filtering: videoFilteringSchema.optional(),
};

export function validateVideoPlacementData(
  project: AuthoringProject,
  video: {
    video: z.infer<typeof assetRefSchema>;
    startMs: number;
    endMs: number | null;
    transparency?: VideoTransparency;
  },
  path: string,
): (ProjectValidationDiagnosticLike & { path: string })[] {
  const diagnostics: (ProjectValidationDiagnosticLike & { path: string })[] = [];
  if (!video.transparency || video.transparency.mode !== 'external-mask') return diagnostics;
  const maskId = video.transparency.mask.$ref.id;
  const maskAsset = project.assets[maskId];
  const maskData = maskAsset ? parseAssetData(maskAsset.data) : null;
  const maskPath = `${path}/transparency/mask/$ref`;
  if (!maskAsset) {
    diagnostics.push({
      severity: 'error',
      path: maskPath,
      category: 'Stages',
      code: 'video.mask.asset-missing',
      message: `Missing video mask Asset '${maskId}'.`,
    });
    return diagnostics;
  }
  if (maskData?.kind !== 'image' && maskData?.kind !== 'video') {
    diagnostics.push({
      severity: 'error',
      path: maskPath,
      category: 'Stages',
      code: 'video.mask.asset-kind',
      message: `Video mask Asset '${maskId}' must be an Image or Video Asset.`,
    });
    return diagnostics;
  }
  if (maskData.kind === 'video') {
    const maskDurationMs =
      maskData.preview?.durationSeconds !== undefined
        ? Math.round(maskData.preview.durationSeconds * 1000)
        : null;
    const pictureAsset = project.assets[video.video.$ref.id];
    const pictureData = pictureAsset ? parseAssetData(pictureAsset.data) : null;
    const pictureDurationMs =
      pictureData?.kind === 'video' && pictureData.preview?.durationSeconds !== undefined
        ? Math.round(pictureData.preview.durationSeconds * 1000)
        : null;
    if (maskDurationMs !== null) {
      if (video.endMs !== null) {
        if (maskDurationMs + VIDEO_MASK_DURATION_TOLERANCE_MS < video.endMs) {
          diagnostics.push({
            severity: 'error',
            path: `${path}/transparency/mask`,
            category: 'Stages',
            code: 'video.mask.timeline-mismatch',
            message: `Video mask '${maskId}' duration (${maskDurationMs} ms) is shorter than the trimmed end (${video.endMs} ms).`,
          });
        }
      } else if (
        pictureDurationMs !== null &&
        Math.abs(maskDurationMs - pictureDurationMs) > VIDEO_MASK_DURATION_TOLERANCE_MS
      ) {
        diagnostics.push({
          severity: 'error',
          path: `${path}/transparency/mask`,
          category: 'Stages',
          code: 'video.mask.timeline-mismatch',
          message: `Video mask '${maskId}' duration (${maskDurationMs} ms) does not match picture duration (${pictureDurationMs} ms).`,
        });
      }
    }
  }
  return diagnostics;
}

export const visualSchema = withSchemaDocumentation(
  z.discriminatedUnion('kind', [
    ...rasterVisualSchema.options,
    nativeOperation(
      'animation.source-range',
      strict({
        kind: z.literal('video'),
        video: assetRefSchema,
        ...videoPlacementFields,
        audio: stageVideoAudioSchema
          .optional()
          .describe('Plays the soundtrack of the video. Omit it for a silent video.'),
      }).refine((v) => v.endMs === null || v.endMs > v.startMs, {
        path: ['endMs'],
        message: 'Video end must follow its start.',
      }),
    ),
  ]),
  {
    name: 'Visual',
    notes: [
      'A Stage Visual can reference an Image Asset, a Video Asset or an Animation. An Animation Visual with no motionId uses the Animation default motion.',
    ],
  },
);

export function validateAnimationData(
  project: AuthoringProject,
  animationId: string,
  data: z.infer<typeof animationDataSchema>,
): ProjectValidationDiagnosticLike[] {
  const diagnostics: ProjectValidationDiagnosticLike[] = [];
  const emptyDraft = data.motions.every(
    (motion) => motion.kind === 'sprite-sequence' && motion.frames.length === 0,
  );
  if (emptyDraft)
    diagnostics.push({
      severity: 'warning',
      path: `/animations/${animationId}/data/motions`,
      category: 'Animations',
      code: 'animation.empty',
      message: 'Add image frames before using this Animation.',
    });
  const base = `/animations/${animationId}/data`;
  const motionIds = new Set<string>();
  data.motions.forEach((motion, motionIndex) => {
    if (motionIds.has(motion.id))
      diagnostics.push({
        severity: 'error',
        path: `${base}/motions/${motionIndex}/id`,
        message: `Duplicate Animation motion ID '${motion.id}'.`,
        category: 'Animations',
        code: 'animation.motion.duplicate-id',
      });
    motionIds.add(motion.id);
    if (!emptyDraft && motion.kind === 'sprite-sequence' && !motion.frames.length)
      diagnostics.push({
        severity: 'error',
        path: `${base}/motions/${motionIndex}/frames`,
        category: 'Animations',
        message: 'Animation motions require at least one frame.',
      });
    const duration = animationMotionDurationMs(motion);
    const markers = new Set(['start', 'end']);
    motion.markers.forEach((marker, index) => {
      if (markers.has(marker.id) || (duration !== null && marker.timeMs > duration))
        diagnostics.push({
          severity: 'error',
          path: `${base}/motions/${motionIndex}/markers/${index}`,
          message: 'Animation marker must be unique, non-reserved, and within the motion.',
          category: 'Animations',
        });
      markers.add(marker.id);
    });
    if (motion.kind === 'sprite-sequence') {
      motion.frames.forEach((frame, frameIndex) => {
        const assetId = frame.image.$ref.id;
        const asset = project.assets[assetId];
        const assetData = asset ? parseAssetData(asset.data) : null;
        const path = `${base}/motions/${motionIndex}/frames/${frameIndex}/image/$ref`;
        if (!asset)
          diagnostics.push({
            severity: 'error',
            path,
            message: `Missing Animation frame Asset '${assetId}'.`,
            category: 'Animations',
            code: 'animation.frame.asset-missing',
          });
        else if (assetData?.kind !== 'image')
          diagnostics.push({
            severity: 'error',
            path,
            message: `Animation frame Asset '${assetId}' must be an image.`,
            category: 'Animations',
            code: 'animation.frame.asset-kind',
          });
      });
    } else {
      const assetId = motion.video.$ref.id;
      const asset = project.assets[assetId];
      const assetData = asset ? parseAssetData(asset.data) : null;
      const path = `${base}/motions/${motionIndex}/video/$ref`;
      if (!asset)
        diagnostics.push({
          severity: 'error',
          path,
          message: `Missing Animation video Asset '${assetId}'.`,
          category: 'Animations',
          code: 'animation.video.asset-missing',
        });
      else if (assetData?.kind !== 'video')
        diagnostics.push({
          severity: 'error',
          path,
          message: `Animation video Asset '${assetId}' must be a video.`,
          category: 'Animations',
          code: 'animation.video.asset-kind',
        });
      else if (
        motion.sourceRange &&
        assetData.preview?.durationSeconds !== undefined &&
        motion.sourceRange.endMs > Math.round(assetData.preview.durationSeconds * 1000)
      )
        diagnostics.push({
          severity: 'error',
          path: `${base}/motions/${motionIndex}/sourceRange`,
          message: `Video motion source range end (${motion.sourceRange.endMs} ms) exceeds Video Asset '${assetId}' duration.`,
          category: 'Animations',
          code: 'animation.video.source-range-out-of-range',
        });
    }
  });
  if (!motionIds.has(data.defaultMotionId))
    diagnostics.push({
      severity: 'error',
      path: `${base}/defaultMotionId`,
      message: `Default Animation motion '${data.defaultMotionId}' does not exist.`,
      category: 'Animations',
      code: 'animation.default-motion.missing',
    });
  return diagnostics;
}

export function animationMarkerTime(
  motion: z.infer<typeof animationMotionSchema>,
  id: string,
  videoMarkers?: readonly { id: string; timeMs: number }[],
): number | null {
  if (id === 'start') return 0;
  if (id === 'end') return animationMotionDurationMs(motion);
  const local = motion.markers.find((marker) => marker.id === id);
  if (local) return local.timeMs;
  if (motion.kind === 'video' && videoMarkers) {
    const shared = videoMarkers.find((marker) => marker.id === id);
    if (shared) {
      if (!motion.sourceRange) return shared.timeMs;
      if (shared.timeMs >= motion.sourceRange.startMs && shared.timeMs <= motion.sourceRange.endMs)
        return shared.timeMs - motion.sourceRange.startMs;
    }
  }
  return null;
}

export function animationMotionDurationMs(
  motion: z.infer<typeof animationMotionSchema>,
): number | null {
  if (motion.kind === 'sprite-sequence')
    return motion.frames.reduce((sum, frame) => sum + frame.durationMs, 0);
  return motion.sourceRange ? motion.sourceRange.endMs - motion.sourceRange.startMs : null;
}

export type AnimationData = z.infer<typeof animationDataSchema>;
export type Visual = z.infer<typeof rasterVisualSchema>;

export function visualImageAssetId(
  project: AuthoringProject,
  visual: z.infer<typeof visualSchema> | null,
): string | null {
  if (!visual || visual.kind === 'video') return null;
  if (visual.kind === 'image') return visual.image.$ref.id;
  const parsed = animationDataSchema.safeParse(project.animations[visual.animation.$ref.id]?.data);
  if (!parsed.success) return null;
  const motionId = visual.motionId ?? parsed.data.defaultMotionId;
  const motion = parsed.data.motions.find((motion) => motion.id === motionId);
  return motion?.kind === 'sprite-sequence' ? (motion.frames[0]?.image.$ref.id ?? null) : null;
}

export function validateVisualData(
  project: AuthoringProject,
  visual: Visual,
  path: string,
): (ProjectValidationDiagnosticLike & { path: string })[] {
  if (visual.kind === 'animation' && visual.playback && path.includes('/animationClips/'))
    return [
      {
        severity: 'error',
        path: `${path}/playback`,
        category: 'Animations',
        message:
          'Character clip Visuals use choreography timing; explicit reusable playback policy is not admitted here.',
      },
    ];
  if (visual.kind === 'image') {
    const asset = project.assets[visual.image.$ref.id];
    return asset && parseAssetData(asset.data)?.kind === 'image'
      ? []
      : [
          {
            severity: 'error',
            path: `${path}/image/$ref`,
            category: 'Interactables',
            message: `Visual must reference a valid Image Asset '${visual.image.$ref.id}'.`,
          },
        ];
  }
  const parsed = animationDataSchema.safeParse(project.animations[visual.animation.$ref.id]?.data);
  if (!parsed.success)
    return [
      {
        severity: 'error',
        path: `${path}/animation/$ref`,
        category: 'Interactables',
        message: `Missing or invalid Animation '${visual.animation.$ref.id}'.`,
      },
    ];
  const motionId = visual.motionId ?? parsed.data.defaultMotionId;
  const motion = parsed.data.motions.find((motion) => motion.id === motionId);
  if (motion?.kind === 'sprite-sequence' && !motion.frames.length)
    return [
      {
        severity: 'error',
        path: `${path}/motionId`,
        category: 'Animations',
        message: 'An empty Animation motion cannot be used as a Visual.',
      },
    ];
  const motionVideoMarkers =
    motion?.kind === 'video'
      ? (parseAssetData(project.assets[motion.video.$ref.id]?.data)?.videoMarkers ?? undefined)
      : undefined;
  const range = visual.playback?.loopRange;
  if (motion && range) {
    const start = animationMarkerTime(motion, range.start, motionVideoMarkers);
    const end = animationMarkerTime(motion, range.end, motionVideoMarkers);
    const unresolvedPreparedEnd =
      motion.kind === 'video' && !motion.sourceRange && range.end === 'end' && end === null;
    if (start === null || (!unresolvedPreparedEnd && (end === null || start >= end)))
      return [
        {
          severity: 'error',
          path: `${path}/playback/loopRange`,
          category: 'Animations',
          message: 'Loop markers must exist and delimit a positive forward range.',
        },
      ];
  }
  const marker = visual.playback?.initialMarker;
  if (
    motion &&
    marker &&
    marker !== 'start' &&
    marker !== 'end' &&
    animationMarkerTime(motion, marker, motionVideoMarkers) === null
  )
    return [
      {
        severity: 'error',
        path: `${path}/playback/initialMarker`,
        category: 'Animations',
        message: `Unknown Animation marker '${marker}'.`,
      },
    ];
  return motion
    ? []
    : [
        {
          severity: 'error',
          path: `${path}/motionId`,
          category: 'Interactables',
          message: `Unknown Animation motion '${motionId}'.`,
        },
      ];
}
