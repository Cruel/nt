import { z } from 'zod';
import { entityIdSchema } from './authoring-common';
import { assetRefSchema } from './authoring-flow';
import { compositionSchemas, compiledCompositionSchemas } from './authoring-composition-contract';

const strict = <Shape extends z.ZodRawShape>(shape: Shape) => z.object(shape).strict();
const finite = z.number().finite();
const timeMs = z.number().int().min(0).max(86_400_000);
const clock = z.enum(['gameplay', 'unscaled']);
const target = z.union([z.literal('self'), z.array(entityIdSchema).min(1).max(128)]);
const easing = z.union([
  z.enum([
    'linear',
    'quadratic-in',
    'quadratic-out',
    'quadratic-in-out',
    'cubic-in',
    'cubic-out',
    'cubic-in-out',
    'quartic-in',
    'quartic-out',
    'quartic-in-out',
    'quintic-in',
    'quintic-out',
    'quintic-in-out',
    'sine-in',
    'sine-out',
    'sine-in-out',
    'exponential-in',
    'exponential-out',
    'exponential-in-out',
    'circular-in',
    'circular-out',
    'circular-in-out',
    'back-in',
    'back-out',
    'back-in-out',
    'bounce-in',
    'bounce-out',
    'bounce-in-out',
    'elastic-in',
    'elastic-out',
    'elastic-in-out',
  ]),
  strict({ x1: finite.min(0).max(1), y1: finite, x2: finite.min(0).max(1), y2: finite }),
]);
const value = z.union([
  z.boolean(),
  finite,
  z.tuple([finite, finite]),
  z.tuple([finite, finite, finite]),
  z.tuple([finite, finite, finite, finite]),
  strict({ r: finite, g: finite, b: finite, a: finite }),
  z.string().regex(/^#[0-9a-fA-F]{6}$/),
]);
const keyframeShape = strict({
  type: z.literal('keyframes'),
  durationMs: timeMs,
  target,
  property: z.enum([
    'position',
    'rotationDeg',
    'scale',
    'pivot',
    'visible',
    'opacity',
    'textReveal',
    'materialParameter',
    'stageParameter',
    'compositionInput',
    'lightColor',
    'lightGroundColor',
    'lightIntensity',
    'lightRange',
    'lightInnerConeAngle',
    'lightOuterConeAngle',
    'model-morph-weight',
    'characterExpression',
    'gazeEyeOffset',
  ]),
  parameter: z.string().min(1).optional(),
  modelNode: z.string().min(1).optional(),
  modelMorph: z.string().min(1).optional(),
  expression: z.string().min(1).optional(),
  frames: z
    .array(strict({ timeMs, value, easing: easing.optional() }))
    .min(1)
    .max(256),
});
const keyframes: z.ZodType<z.infer<typeof keyframeShape>> = z.union([
  keyframeShape.omit({ modelMorph: true, expression: true }).extend({
    property: keyframeShape.shape.property.exclude([
      'model-morph-weight',
      'characterExpression',
      'gazeEyeOffset',
    ]),
  }),
  keyframeShape.omit({ modelNode: true, parameter: true, expression: true }).extend({
    property: z.literal('model-morph-weight'),
    modelMorph: z.string().min(1),
    frames: z
      .array(strict({ timeMs, value: finite, easing: easing.optional() }))
      .min(1)
      .max(256),
  }),
  keyframeShape.omit({ modelNode: true, modelMorph: true, parameter: true }).extend({
    property: z.literal('characterExpression'),
    expression: z.string().min(1),
    frames: z
      .array(strict({ timeMs, value: finite.min(0).max(1), easing: easing.optional() }))
      .min(1)
      .max(256),
  }),
  keyframeShape
    .omit({ modelNode: true, modelMorph: true, parameter: true, expression: true })
    .extend({
      property: z.literal('gazeEyeOffset'),
      frames: z
        .array(strict({ timeMs, value: z.tuple([finite, finite]), easing: easing.optional() }))
        .min(1)
        .max(256),
    }),
]);
const oscillate = strict({
  type: z.literal('oscillate'),
  durationMs: timeMs,
  target,
  kind: z.enum(['horizontal', 'vertical', 'scale', 'parameter', 'compositionInput']),
  /** Canonical Stage parameter path for `parameter`, or a mount input name for `compositionInput`. */
  parameter: z.string().min(1).optional(),
  amplitude: finite,
  periodMs: timeMs.min(1),
  phaseOffsetMs: timeMs.optional(),
  space: z.enum(['local', 'viewport']).optional(),
  clock: clock.optional(),
});
const wait = strict({ type: z.literal('wait'), durationMs: timeMs });
const modelClipFields = {
  type: z.literal('modelClip'),
  durationMs: timeMs.min(1),
  target,
  clip: z.string().min(1).optional(),
  layer: z.number().int().min(0).max(7).optional(),
  mode: z.enum(['override', 'additive']).optional(),
  layerMask: z.string().min(1).optional(),
  loop: z.enum(['once', 'loop']).optional(),
  playbackRate: finite.positive().optional(),
  weight: finite.min(0).max(1).optional(),
  fadeInMs: timeMs.optional(),
  fadeOutMs: timeMs.optional(),
};
type ModelClipSegment<Asset> = z.infer<z.ZodObject<typeof modelClipFields>> & { clipAsset: Asset };
export type MotionSegmentData<Asset = z.infer<typeof assetRefSchema>> =
  | z.infer<typeof keyframes>
  | z.infer<typeof oscillate>
  | z.infer<typeof wait>
  | ModelClipSegment<Asset>
  | { type: 'sequence' | 'parallel'; durationMs: number; children: MotionSegmentData<Asset>[] }
  | {
      type: 'stagger';
      durationMs: number;
      stepMs: number;
      children: MotionSegmentData<Asset>[];
      targets?: z.infer<typeof target>[];
    };
function segmentSchema<Asset>(modelClip: z.ZodType<ModelClipSegment<Asset>>, title: string) {
  const segment: z.ZodType<MotionSegmentData<Asset>> = z
    .lazy(() =>
      z.union([
        keyframes,
        oscillate,
        wait,
        modelClip,
        strict({
          type: z.enum(['sequence', 'parallel']),
          durationMs: timeMs,
          children: z.array(segment).min(1).max(64),
        }),
        strict({
          type: z.literal('stagger'),
          durationMs: timeMs,
          stepMs: timeMs,
          children: z.array(segment).min(1).max(64),
          targets: z.array(target).min(1).max(64).optional(),
        }),
      ]),
    )
    .meta({ title });
  return segment;
}
export const motionSegmentSchema = segmentSchema(
  strict({
    ...modelClipFields,
    clipAsset: assetRefSchema,
  }),
  'MotionSegment',
);
const compiledMotionSegmentSchema = segmentSchema(
  strict({
    ...modelClipFields,
    clipAsset: strict({ kind: z.literal('asset'), id: entityIdSchema }),
  }),
  'CompiledMotionSegment',
);

/** A marker-only track has an empty root group. Native validation requires its markers. */
const markerOnlyRoot = strict({
  type: z.enum(['sequence', 'parallel']),
  durationMs: timeMs,
  children: z.array(motionSegmentSchema).max(0),
});
const root: z.ZodType<MotionSegmentData> = z.union([motionSegmentSchema, markerOnlyRoot]);

const trackFields = {
  durationMs: timeMs,
  root,
  loop: z.enum(['once', 'loop', 'ping-pong']).optional(),
  blend: z.enum(['replace', 'additive']).optional(),
  playbackRate: finite.positive().max(64).optional(),
  clock: clock.optional(),
};
const markers = <T extends z.ZodType>(signal: T) =>
  z
    .array(
      strict({
        timeMs,
        name: z.string().min(1),
        payload: z.union([z.boolean(), finite, z.string()]).optional(),
        signal: z.union([z.string().min(1), signal]).optional(),
      }),
    )
    .max(32)
    .optional();

export const motionTrackSchema = strict({
  id: entityIdSchema,
  ...trackFields,
  markers: markers(compositionSchemas.emission),
});
export const compiledMotionTrackSchema = strict({
  id: entityIdSchema,
  ...trackFields,
  root: compiledMotionSegmentSchema,
  markers: markers(compiledCompositionSchemas.emission),
});
export const motionTrackDataSchema = strict({
  kind: z.literal('motion-track'),
  ...trackFields,
  markers: markers(compositionSchemas.emission),
});
export type MotionTrackData = z.infer<typeof motionTrackDataSchema>;

export function defaultMotionTrackData(): MotionTrackData {
  return {
    kind: 'motion-track',
    durationMs: 0,
    root: {
      type: 'keyframes',
      durationMs: 0,
      target: 'self',
      property: 'position',
      frames: [{ timeMs: 0, value: [0, 0, 0] }],
    },
  };
}
