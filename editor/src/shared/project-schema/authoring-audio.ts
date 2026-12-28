import { z } from 'zod';
import { entityIdSchema } from './authoring-common';
import { characterRefSchema, roomRefSchema } from './authoring-flow';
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

export function validateAudioCueBinding(
  value: { purpose: string; pan: number; spatialBinding?: AcousticSettings | null },
  context: z.RefinementCtx,
) {
  const binding = value.spatialBinding;
  if (!binding) return;
  const issue = (path: string[], message: string) =>
    context.addIssue({ code: 'custom', path, message });
  if (value.purpose === 'ui-sound')
    issue(['spatialBinding'], 'UI Sound cannot carry a Spatial Binding.');
  if (binding.mode === 'spatial' && value.pan !== 0)
    issue(['pan'], 'Spatial mode cannot use a manual pan. Set pan to 0 or mode to pan.');
  if (audioBindingMode(binding, value.purpose) === 'pan')
    for (const field of ['attenuation', 'cone'] as const)
      if (binding[field])
        issue(['spatialBinding', field], `Pan mode cannot use ${field}. Set mode to spatial.`);
}

export function validateAudioCueTiming(
  value: {
    action: string;
    purpose: string;
    pan: number;
    lifetime: string;
    startMs?: number;
    loopRange?: unknown;
    spatialBinding?: (AcousticSettings & { sampling?: string }) | null;
  },
  context: z.RefinementCtx,
) {
  validateAudioCueBinding(value, context);
  if (value.spatialBinding && value.action !== 'play' && value.action !== 'fade-in')
    context.addIssue({
      code: 'custom',
      path: ['spatialBinding'],
      message: 'Stopping audio cannot carry a Spatial Binding.',
    });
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

export const acousticModeValues = ['pan', 'spatial'] as const;
export type AcousticMode = (typeof acousticModeValues)[number];
export const attenuationModelValues = ['inverse', 'linear', 'exponential'] as const;
export const audioSpatialNodeOwnerValues = [
  'invocation',
  'active-room',
  'runtime-session',
  'room',
] as const;
export const acousticBounds = {
  distance: [0, 100_000],
  rolloff: [0, 16],
  degrees: [0, 360],
  unit: [0, 1],
} as const;
export const acousticDefaults = {
  attenuation: { model: 'inverse', minDistance: 1, maxDistance: 100, rolloff: 1 },
  cone: { innerDegrees: 360, outerDegrees: 360, outerGain: 0 },
} as const;

const [, maxDistance] = acousticBounds.distance;
export const audioAttenuationSchema = strict({
  model: z.enum(attenuationModelValues).optional(),
  minDistance: z.number().positive().max(maxDistance).optional(),
  maxDistance: z.number().positive().max(maxDistance).optional(),
  silenceDistance: z
    .number()
    .positive()
    .max(3.4028234663852886e38)
    .optional()
    .describe('Metres. Fades to silence between maxDistance and this distance.'),
  rolloff: z.number().min(acousticBounds.rolloff[0]).max(acousticBounds.rolloff[1]).optional(),
});
const degrees = z.number().min(acousticBounds.degrees[0]).max(acousticBounds.degrees[1]);
export const audioConeSchema = strict({
  innerDegrees: degrees
    .optional()
    .describe('Full opening angle, unlike the half-angles of a Spot Light.'),
  outerDegrees: degrees
    .optional()
    .describe('Full opening angle, unlike the half-angles of a Spot Light.'),
  outerGain: z.number().min(0).max(1).optional(),
});
export type AudioAttenuation = z.infer<typeof audioAttenuationSchema>;
export type AudioCone = z.infer<typeof audioConeSchema>;

const audioSpatialSettings = {
  mode: z
    .enum(acousticModeValues)
    .optional()
    .describe(
      'spatial applies distance and cone in World Stages. Sound Effects and Ambience default to spatial, Voice and Music to pan. A Canvas always pans.',
    ),
  sampling: z
    .enum(audioSpatialSamplingValues)
    .optional()
    .describe(
      'snapshot keeps the point where the cue fired. track follows the target. Voice and desired loops default to track, other cues to snapshot. Desired loops only track.',
    ),
  attenuation: audioAttenuationSchema.optional(),
  cone: audioConeSchema.optional(),
};

export function audioSpatialBindingSchemaFor<R extends z.ZodType, C extends z.ZodType>(
  room: R,
  character: C,
) {
  return z.discriminatedUnion('kind', [
    strict({
      kind: z.literal('scene-actor'),
      slotId: entityIdSchema.describe(
        'Actor slot of the Scene that owns the cue, or of the Scene that called the Dialogue.',
      ),
      ...audioSpatialSettings,
    }),
    strict({
      kind: z.literal('room-anchor'),
      room,
      anchorId: entityIdSchema,
      ...audioSpatialSettings,
    }),
    strict({
      kind: z.literal('stage-node'),
      owner: z
        .enum(audioSpatialNodeOwnerValues)
        .optional()
        .describe(
          'Owner of the Stage mount. Defaults to the owner of the cue, and to active-room in a Dialogue. Other owners are never searched.',
        ),
      room: room.optional().describe('Required when owner is room, and only then.'),
      slotId: entityIdSchema,
      address: strict({
        compositionInstances: z.array(z.array(entityIdSchema).min(1)).max(0),
        terminal: z.array(entityIdSchema).min(1).max(128),
      }).describe('Public Stage Node. Nodes inside a Composition are private.'),
      ...audioSpatialSettings,
    }),
    strict({
      kind: z.literal('character-presentation'),
      actor: z
        .discriminatedUnion('kind', [
          strict({ kind: z.literal('character'), character }),
          strict({
            kind: z.literal('room-cast'),
            room,
            slotId: entityIdSchema.describe('Stage mount slot of the Room.'),
            entryId: entityIdSchema.describe('Cast entry of the Stage mounted there.'),
          }),
          strict({ kind: z.literal('dialogue-slot'), slotId: entityIdSchema }),
          strict({ kind: z.literal('scoped'), instanceId: entityIdSchema }),
        ])
        .describe(
          'One exact presentation. character is the Character placed in the Room by game state, room-cast a cast entry, dialogue-slot a Stage Slot of this Dialogue, scoped a named runtime instance.',
        ),
      ...audioSpatialSettings,
    }),
  ]);
}

interface AcousticSettings {
  mode?: string;
  attenuation?: AudioAttenuation;
  cone?: AudioCone;
}

export function audioBindingMode(
  binding: Pick<AcousticSettings, 'mode'>,
  purpose: string,
): AcousticMode {
  if (binding.mode === 'pan' || binding.mode === 'spatial') return binding.mode;
  return purpose === 'sound-effect' || purpose === 'ambience' ? 'spatial' : 'pan';
}

// The cutoff multiplies a gain that linear falloff has already brought to zero.
export function redundantSilenceDistance(value: AudioAttenuation | undefined) {
  return (
    value?.silenceDistance !== undefined &&
    value.model === 'linear' &&
    (value.rolloff ?? acousticDefaults.attenuation.rolloff) >= 1
  );
}

export function validateAudioSpatialBinding(
  value: AcousticSettings & { kind: string; owner?: unknown; room?: unknown },
  context: z.RefinementCtx,
) {
  const issue = (path: string[], message: string) =>
    context.addIssue({ code: 'custom', path, message });
  if (value.kind === 'stage-node' && (value.owner === 'room') !== (value.room !== undefined))
    issue(['room'], 'A Stage Node binding names a Room exactly when owner is room.');
  validateAcousticSettings(value, issue);
}

function validateAcousticSettings(
  value: AcousticSettings,
  issue: (path: string[], message: string) => void,
) {
  const attenuation = { ...acousticDefaults.attenuation, ...value.attenuation };
  if (attenuation.minDistance >= attenuation.maxDistance)
    issue(['attenuation', 'maxDistance'], 'maxDistance must be greater than minDistance.');
  if (
    value.attenuation?.silenceDistance !== undefined &&
    value.attenuation.silenceDistance <= attenuation.maxDistance
  )
    issue(['attenuation', 'silenceDistance'], 'silenceDistance must be greater than maxDistance.');
  const cone = { ...acousticDefaults.cone, ...value.cone };
  if (cone.innerDegrees > cone.outerDegrees)
    issue(['cone', 'innerDegrees'], 'innerDegrees cannot exceed outerDegrees.');
}

export const audioSpatialBindingSchema = nativeOperation(
  'audio.spatial-binding',
  audioSpatialBindingSchemaFor(roomRefSchema, characterRefSchema).superRefine(
    validateAudioSpatialBinding,
  ),
);
export type AudioSpatialBinding = z.infer<typeof audioSpatialBindingSchema>;

export const audioSourcePurposeValues = ['ambience', 'sound-effect'] as const;
export const audioSourcePausePolicyValues = ['gameplay', 'unscaled'] as const;

export const audioSourcePlaybackValues = ['loop', 'one-shot', 'interval'] as const;
export type AudioSourcePlayback = (typeof audioSourcePlaybackValues)[number];
export const audioSourceBounds = { intervalMs: [1, 86_400_000], pitchJitter: [0, 12] } as const;
export const defaultAudioSourcePurpose = (playback: AudioSourcePlayback) =>
  playback === 'one-shot' ? 'sound-effect' : 'ambience';
/** Fields that only some playback modes take. */
export const audioSourceModeFields: Readonly<Record<AudioSourcePlayback, readonly string[]>> = {
  loop: ['playing', 'loopRange'],
  'one-shot': ['pitchJitter'],
  interval: ['playing', 'pitchJitter', 'minIntervalMs', 'maxIntervalMs'],
};
const intervalMs = z
  .number()
  .int()
  .min(audioSourceBounds.intervalMs[0])
  .max(audioSourceBounds.intervalMs[1]);

/** The embedded soundtrack of a direct Stage video. An empty block plays ordinary stereo. */
export const stageVideoAudioSchema = nativeOperation(
  'audio.stage-video',
  strict({
    volume: z.number().min(0).max(1).optional().describe('0 to 1. Defaults to 1.'),
    mode: z
      .enum(acousticModeValues)
      .optional()
      .describe(
        'Tracks this Node. pan only moves the sound left and right, spatial also applies distance and cone in World Stages. Omit it for ordinary stereo.',
      ),
    attenuation: audioAttenuationSchema.optional(),
    cone: audioConeSchema.optional(),
  }).superRefine((audio, context) => {
    const issue = (path: string[], message: string) =>
      context.addIssue({ code: 'custom', path, message });
    validateAcousticSettings(audio, issue);
    if (audio.mode === 'spatial') return;
    for (const field of ['attenuation', 'cone'] as const)
      if (audio[field]) issue([field], `Only spatial mode can use ${field}. Set mode to spatial.`);
  }),
);
export type StageVideoAudio = z.infer<typeof stageVideoAudioSchema>;

/** The sound of one Stage Node. Its gain and pitch also accept runtime writers. */
export function audioSourceSchemaFor<A extends z.ZodType>(
  asset: A,
  gain: z.ZodNumber,
  pitch: z.ZodNumber,
) {
  return nativeOperation(
    'audio.stage-source',
    strict({
      asset,
      playback: z
        .enum(audioSourcePlaybackValues)
        .describe(
          'loop repeats while its Stage is mounted. one-shot plays when triggered. interval plays after each random delay.',
        ),
      purpose: z
        .enum(audioSourcePurposeValues)
        .optional()
        .describe('Defaults to sound-effect for one-shot and to ambience otherwise.'),
      playing: z.boolean().optional().describe('Defaults to true. Not for one-shot.'),
      minIntervalMs: intervalMs
        .optional()
        .describe('Shortest delay before each firing. Required for interval.'),
      maxIntervalMs: intervalMs
        .optional()
        .describe('Longest delay before each firing. Required for interval.'),
      pitchJitter: z
        .number()
        .finite()
        .min(audioSourceBounds.pitchJitter[0])
        .max(audioSourceBounds.pitchJitter[1])
        .optional()
        .describe('Random pitch change of each firing, in semitones either way. Not for loop.'),
      gain: gain.optional(),
      pitch: pitch.optional().describe('Playback speed ratio. Also changes the speed.'),
      loopRange: audioLoopOverrideSchema
        .optional()
        .describe("inherit, the default, repeats between the Asset's audioLoop markers."),
      pausePolicy: z
        .enum(audioSourcePausePolicyValues)
        .optional()
        .describe('gameplay, the default, stops with gameplay pause. unscaled keeps playing.'),
      mode: z
        .enum(acousticModeValues)
        .optional()
        .describe(
          'spatial, the default, applies distance and cone in World Stages. A Canvas always pans.',
        ),
      attenuation: audioAttenuationSchema.optional(),
      cone: audioConeSchema.optional(),
    }).superRefine((source, context) => {
      const value: AcousticSettings = source;
      const issue = (path: string[], message: string) =>
        context.addIssue({ code: 'custom', path, message });
      validateAcousticSettings(value, issue);
      if (value.mode === 'pan')
        for (const field of ['attenuation', 'cone'] as const)
          if (value[field]) issue([field], `Pan mode cannot use ${field}. Set mode to spatial.`);
      const taken = audioSourceModeFields[source.playback];
      for (const field of [
        'playing',
        'loopRange',
        'pitchJitter',
        'minIntervalMs',
        'maxIntervalMs',
      ] as const) {
        if (source[field] !== undefined && !taken.includes(field))
          issue([field], `Playback ${source.playback} cannot use ${field}.`);
        if (source[field] === undefined && field.endsWith('IntervalMs') && taken.includes(field))
          issue([field], `Playback interval requires ${field}.`);
      }
      if ((source.maxIntervalMs ?? Infinity) < (source.minIntervalMs ?? 0))
        issue(['maxIntervalMs'], 'The longest interval cannot be below the shortest.');
    }),
  );
}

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
