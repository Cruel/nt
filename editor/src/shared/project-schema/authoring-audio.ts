import { z } from 'zod';
import { entityIdSchema } from './authoring-common';
import { roomRefSchema } from './authoring-flow';
import { audioLoopRangeSchema } from './authoring-assets';
import { nativeOperation } from './native-schema-operations';

const strict = <T extends z.ZodRawShape>(shape: T) => z.object(shape).strict();

export const audioStartMsSchema = z.number().int().nonnegative().max(Number.MAX_SAFE_INTEGER);
export const audioLoopOverrideSchema = z.union([
  z.literal('inherit'),
  z.literal('full'),
  nativeOperation(
    'audio.loop-range',
    audioLoopRangeSchema.refine((range) => range.startMs < range.endMs, {
      path: ['endMs'],
      message: 'Audio loop end must be after its start.',
    }),
  ),
]);

export function validateAudioCueTiming(
  value: {
    action: string;
    lifetime: string;
    startMs?: number;
    loopRange?: unknown;
    spatialBinding?: { sampling?: string } | null;
  },
  context: z.RefinementCtx,
) {
  if (value.loopRange !== undefined && value.lifetime !== 'desired-loop')
    context.addIssue({
      code: 'custom',
      path: ['loopRange'],
      message: 'Only desired looping audio accepts loopRange.',
    });
  if (value.lifetime === 'desired-loop' && value.spatialBinding?.sampling === 'snapshot')
    context.addIssue({
      code: 'custom',
      path: ['spatialBinding', 'sampling'],
      message: 'Desired looping audio can only track its Spatial Binding.',
    });
  if (value.startMs !== undefined && value.action !== 'play' && value.action !== 'fade-in')
    context.addIssue({
      code: 'custom',
      path: ['startMs'],
      message: 'Audio startMs requires playback.',
    });
}

export const audioPurposeValues = [
  'music',
  'ambience',
  'voice',
  'sound-effect',
  'ui-sound',
] as const;
export type AudioPurpose = (typeof audioPurposeValues)[number];

export const audioPausePolicyValues = ['gameplay', 'owner', 'unscaled'] as const;
export type AudioPausePolicy = (typeof audioPausePolicyValues)[number];

export const audioLifetimeValues = ['desired-loop', 'one-shot'] as const;
export type AudioLifetime = (typeof audioLifetimeValues)[number];

export const audioCausalityValues = ['causal', 'disposable'] as const;
export type AudioCausality = (typeof audioCausalityValues)[number];

export const audioSkipBehaviorValues = ['stop', 'suppress', 'play'] as const;
export type AudioSkipBehavior = (typeof audioSkipBehaviorValues)[number];

export const audioSpatialSamplingValues = ['snapshot', 'track'] as const;
export type AudioSpatialSampling = (typeof audioSpatialSamplingValues)[number];
const audioSpatialSamplingSchema = z
  .enum(audioSpatialSamplingValues)
  .optional()
  .describe(
    'snapshot keeps the point where the cue fired. track follows the target. Voice and desired loops default to track, other cues to snapshot. Desired loops only track.',
  );
export const audioSpatialBindingSchema = z.discriminatedUnion('kind', [
  strict({
    kind: z.literal('scene-actor'),
    slotId: entityIdSchema,
    sampling: audioSpatialSamplingSchema,
  }),
  strict({
    kind: z.literal('room-anchor'),
    room: roomRefSchema,
    anchorId: entityIdSchema,
    sampling: audioSpatialSamplingSchema,
  }),
]);
export type AudioSpatialBinding = z.infer<typeof audioSpatialBindingSchema>;

export const audioFilterKindValues = ['high-pass', 'low-pass', 'reverb'] as const;
export const audioFilterOwnerValues = ['scene', 'dialogue', 'current-room', 'session'] as const;
const filterablePurposeValues = ['music', 'ambience', 'voice', 'sound-effect'] as const;
export const audioFilterBounds = {
  fadeMs: [0, 30_000],
  cutoffHz: [20, 20_000],
  unit: [0, 1],
} as const;
const unit = z.number().finite().min(audioFilterBounds.unit[0]).max(audioFilterBounds.unit[1]);
const passOrder = z.union([z.literal(2), z.literal(4)]);

// Authored targets omit instanceOwner to select the declaring owner (or Session for BGM).
// Compiled targets make the resolution policy explicit; runtime frame IDs remain runtime-owned.
export const audioFilterTargetSchema = z.union([
  strict({ kind: z.literal('bus'), purpose: z.enum(filterablePurposeValues) }),
  strict({
    kind: z.literal('instance'),
    instanceId: entityIdSchema,
    instanceOwner: z.enum(audioFilterOwnerValues).optional(),
  }),
  strict({
    kind: z.literal('instance'),
    instanceId: entityIdSchema,
    instanceOwner: z.literal('room'),
    instanceRoom: roomRefSchema,
  }),
]);

export const compiledAudioFilterTargetSchema = z.union([
  strict({ kind: z.literal('bus'), purpose: z.enum(filterablePurposeValues) }),
  strict({
    kind: z.literal('instance'),
    instanceId: entityIdSchema,
    instanceOwner: z.enum(['declaring', ...audioFilterOwnerValues]),
  }),
  strict({
    kind: z.literal('instance'),
    instanceId: entityIdSchema,
    instanceOwner: z.literal('room'),
    instanceRoom: strict({ kind: z.literal('room'), id: entityIdSchema }),
  }),
]);

// Distinct union variants ensure both the generated native schema and Zod reject
// all on upsert, parameters on remove, and incompatible filter parameter shapes.
export function audioFilterMutationSchemaFor<Shape extends z.ZodRawShape, Target extends z.ZodType>(
  base: Shape,
  target: Target,
  compiled = false,
) {
  const fadeMs = z.number().int().min(audioFilterBounds.fadeMs[0]).max(audioFilterBounds.fadeMs[1]);
  const common = { ...base, target, fadeMs: compiled ? fadeMs : fadeMs.default(0) };
  return z.discriminatedUnion('action', [
    z.discriminatedUnion('filterKind', [
      strict({
        ...common,
        action: z.literal('upsert'),
        filterKind: z.enum(['high-pass', 'low-pass']),
        params: strict({
          cutoffHz: z
            .number()
            .finite()
            .min(audioFilterBounds.cutoffHz[0])
            .max(audioFilterBounds.cutoffHz[1]),
          order: compiled ? passOrder : passOrder.default(2),
          wet: compiled ? unit : unit.default(1),
        }),
      }),
      strict({
        ...common,
        action: z.literal('upsert'),
        filterKind: z.literal('reverb'),
        params: strict({
          roomSize: unit,
          damping: unit,
          wet: compiled ? unit : unit.default(0.35),
          width: compiled ? unit : unit.default(1),
        }),
      }),
    ]),
    strict({
      ...common,
      action: z.literal('remove'),
      filterKind: z.enum([...audioFilterKindValues, 'all']),
      params: compiled ? z.null() : z.null().default(null),
    }),
  ]);
}

export function compileAudioFilterTarget(
  target: z.infer<typeof audioFilterTargetSchema> | z.infer<typeof compiledAudioFilterTargetSchema>,
): z.infer<typeof compiledAudioFilterTargetSchema> {
  if (target.kind === 'bus') return target;
  if (target.instanceOwner === 'room') {
    return {
      ...target,
      instanceRoom: {
        kind: 'room',
        id: '$ref' in target.instanceRoom ? target.instanceRoom.$ref.id : target.instanceRoom.id,
      },
    };
  }
  return {
    ...target,
    instanceOwner:
      target.instanceOwner ?? (target.instanceId === 'background-music' ? 'session' : 'declaring'),
  };
}

const audioFilterFieldsSchema = audioFilterMutationSchemaFor({}, audioFilterTargetSchema);
export type AudioFilterFieldsData = z.infer<typeof audioFilterFieldsSchema>;
const compiledAudioFilterFieldsSchema = audioFilterMutationSchemaFor(
  {},
  compiledAudioFilterTargetSchema,
  true,
);
type CompiledAudioFilterFieldsData = z.infer<typeof compiledAudioFilterFieldsSchema>;

// Preserve the discriminated filterKind/params pairing in both authored lowering paths.
export function compileAudioFilterMutation(
  source: AudioFilterFieldsData,
): CompiledAudioFilterFieldsData {
  const common = {
    target: compileAudioFilterTarget(source.target),
    fadeMs: source.fadeMs,
  };
  if (source.action === 'remove')
    return { ...common, action: source.action, filterKind: source.filterKind, params: null };
  if (source.filterKind === 'reverb')
    return {
      ...common,
      action: source.action,
      filterKind: source.filterKind,
      params: source.params,
    };
  return { ...common, action: source.action, filterKind: source.filterKind, params: source.params };
}

export const audioPurposeMixSchema = strict({
  volume: z.number().finite().min(0).max(1),
  muted: z.boolean(),
});

export const voiceDuckingSchema = strict({
  enabled: z.boolean(),
  musicGain: z.number().finite().min(0).max(1),
  ambienceGain: z.number().finite().min(0).max(1),
  attackMs: z.number().int().min(0).max(5000).optional(),
  releaseMs: z.number().int().min(0).max(10000).optional(),
  holdMs: z.number().int().min(0).max(5000).optional(),
});

export const projectAudioSettingsSchema = strict({
  purposes: strict({
    music: audioPurposeMixSchema,
    ambience: audioPurposeMixSchema,
    voice: audioPurposeMixSchema,
    'sound-effect': audioPurposeMixSchema,
    'ui-sound': audioPurposeMixSchema,
  }),
  voiceDucking: voiceDuckingSchema,
});

export const DEFAULT_PROJECT_AUDIO_SETTINGS = {
  purposes: {
    music: { volume: 1, muted: false },
    ambience: { volume: 1, muted: false },
    voice: { volume: 1, muted: false },
    'sound-effect': { volume: 1, muted: false },
    'ui-sound': { volume: 1, muted: false },
  },
  voiceDucking: { enabled: false, musicGain: 0.5, ambienceGain: 0.5 },
} as const;

export type ProjectAudioSettings = z.infer<typeof projectAudioSettingsSchema>;
