import {
  playbackWaitSchema,
  stagePlaybackCommandSchema,
  videoPlaybackCommandSchema,
} from './stage-playback';
import { z } from 'zod';
import { compositionSchemas } from './authoring-composition-contract';
import { narrativeRefsField } from './authoring-narrative-references';
import { nativeOperation } from './native-schema-operations';
import { parseAssetData } from './authoring-assets';
import { entityIdSchema, expressionWeightSchema, layoutContractIdSchema } from './authoring-common';
import { imageNormalizedRectSchema } from './authoring-hotspots';
import {
  audioCausalityValues,
  audioFilterMutationSchemaFor,
  audioFilterTargetSchema,
  audioLifetimeValues,
  audioLoopOverrideSchema,
  audioStartMsSchema,
  validateAudioCueTiming,
  audioSpatialBindingSchema,
  audioPausePolicyValues,
  audioPurposeValues,
  audioSkipBehaviorValues,
} from './authoring-audio';
import {
  assetRefSchema,
  characterRefSchema,
  conditionSchema,
  compositionRefSchema,
  dialogueRefSchema,
  gameplayCommandSchema,
  inlineTextContent,
  interactableRefSchema,
  layoutRefSchema,
  materialRefSchema,
  stageMotionTrackRefSchema,
  roomRefSchema,
  runtimeScalarSchema,
  sceneRefSchema,
  scriptRefSchema,
  stageRefSchema,
  textContentSchema,
  textSourceSchema,
  variableRefSchema,
  verbRefSchema,
} from './authoring-flow';
import type { GameplayCommand } from './authoring-flow';
import type { AuthoringProject, AuthoringRecordBase } from './authoring-project';
import { audioSpatialTargetIssues } from './authoring-rooms';
import { archetypeRefSchema } from './authoring-archetypes';
import { characterInitialWorldLocationSchema } from './authoring-characters';
import { interactionSubjectSchema } from './authoring-features';
import { interactableLocationSchema } from './authoring-interactables';
import { validateVariableRuntimeValue } from './authoring-variable-usage';
import { validateCondition as validateSharedCondition } from './authoring-condition-validation';
import { materialApplicationSchema } from './authoring-material-applications';
import { withSchemaDocumentation } from './schema-documentation';
import { resolvedMaterialUsesCustomShader, resolveMaterialData } from './authoring-materials';
import {
  isMaterialLutType,
  isUniformValueCompatible,
  plainShaderUniformValueSchema,
} from './authoring-shaders';
import {
  stageMountOptionsShape,
  spatialLightPatchSchema,
  stageParameterPatchSchema,
  stageImpulseSchema,
  validateModelPlaybackCommand,
  modelAuthoritativeGazeSchema,
  modelIkCommandIntentSchema,
} from './authoring-spatial';
import { luaExplicitDependenciesSchema } from './authoring-lua-analysis';

const strict = <T extends z.ZodRawShape>(shape: T) => z.object(shape).strict();

export const sceneStepTypeValues = [
  'set-background',
  'actor-cue',
  'call-scene',
  'start-detached-scene',
  'call-dialogue',
  'resume-dialogue',
  'show-text',
  'audio-cue',
  'audio-filter',
  'set-variable',
  'gameplay-effect-batch',
  'runtime-world-transaction',
  'directed-room-change',
  'navigation-attempt',
  'call-interaction',
  'run-lua',
  'wait',
  'conditional-branch',
  'choice',
  'set-layout',
  'mount-stage',
  'unmount-stage',
  'run-stage-activity',
  'material-parameter',
  'postprocess-effect',
  'stage-motion',
  'set-composition-inputs',
  'set-stage-transform',
  'set-camera-lens',
  'set-stage-camera',
  'set-stage-light',
  'set-stage-parameters',
  'set-stage-audio-playing',
  'set-stage-audio-loop-range',
  'trigger-stage-audio',
  'set-particle-emitting',
  'trigger-particle-burst',
  'inject-stage-impulse',
  'stage-playback',
  'video-playback',
  'model-playback',
  'play-video',
  'transition-group',
  'comment',
] as const;
export type SceneStepType = (typeof sceneStepTypeValues)[number];

export const sceneBackgroundFitValues = ['cover', 'contain', 'stretch', 'center'] as const;
export const cinematicAudioSourceValues = ['embedded', 'external'] as const;
export type CinematicAudioSource = (typeof cinematicAudioSourceValues)[number];
export const cinematicBackgroundAudioMixValues = ['pause', 'duck', 'continue'] as const;
export type CinematicBackgroundAudioMix = (typeof cinematicBackgroundAudioMixValues)[number];
export const sceneBackgroundTransitionValues = ['none', 'fade', 'cut'] as const;
export const sceneCharacterActionValues = [
  'show',
  'hide',
  'move',
  'profile',
  'pose',
  'expression',
  'appearance',
] as const;
export const sceneCharacterPositionValues = ['left', 'center', 'right', 'custom'] as const;
export const sceneCharacterTransitionValues = ['none', 'fade', 'slide'] as const;
export const sceneAudioPurposeValues = audioPurposeValues;
export const sceneAudioActionValues = ['play', 'stop', 'fade-in', 'fade-out'] as const;
export const sceneLayoutActionValues = ['show', 'hide', 'swap'] as const;
export const sceneLayoutSlotValues = ['hud', 'dialogue-box', 'overlay', 'custom'] as const;
export const sceneLayoutTransitionValues = ['none', 'fade'] as const;
export const sceneTransitionKindValues = ['fade', 'cut', 'dissolve'] as const;
export const sceneMaterialClockValues = ['gameplay', 'unscaled-presentation'] as const;
export const sceneMaterialEasingValues = ['linear', 'ease-in', 'ease-out', 'ease-in-out'] as const;
export const scenePostprocessScopeValues = ['world', 'full-game-viewport'] as const;
export const sceneTransitionGroupChildTypeValues = [
  'set-background',
  'clear-background',
  'actor-cue',
  'set-layout',
] as const;

export const sceneAssetRefSchema = assetRefSchema;
export const sceneMaterialRefSchema = materialRefSchema;
export const sceneCharacterRefSchema = characterRefSchema;
export const sceneDialogueRefSchema = dialogueRefSchema;
export const sceneLayoutRefSchema = layoutRefSchema;
export const sceneVariableRefSchema = variableRefSchema;
export const sceneRoomRefSchema = roomRefSchema;
export const sceneSceneRefSchema = sceneRefSchema;
export const sceneScriptRefSchema = scriptRefSchema;
export const sceneTextSourceSchema = textSourceSchema;
export const sceneTextContentSchema = textContentSchema;
export const sceneConditionSchema = conditionSchema;

const sceneGameplayInstanceRefSchema = z.discriminatedUnion('kind', [
  strict({ kind: z.literal('room'), room: roomRefSchema }),
  strict({ kind: z.literal('character'), character: characterRefSchema }),
  strict({
    kind: z.literal('interactable'),
    interactable: strict({
      $ref: strict({ collection: z.literal('interactables'), id: entityIdSchema }),
    }),
  }),
]);
const sceneInstanceConfigurationSourceSchema = z.discriminatedUnion('kind', [
  strict({ kind: z.literal('archetype'), archetype: archetypeRefSchema }),
  strict({ kind: z.literal('compiled-instance'), instance: sceneGameplayInstanceRefSchema }),
  strict({ kind: z.literal('effective-instance'), instance: sceneGameplayInstanceRefSchema }),
]);
const sceneRuntimeWorldOperationSchema = z.discriminatedUnion('kind', [
  strict({ kind: z.literal('create-room'), source: sceneInstanceConfigurationSourceSchema }),
  strict({
    kind: z.literal('create-character'),
    source: sceneInstanceConfigurationSourceSchema,
    location: characterInitialWorldLocationSchema,
    enabled: z.boolean(),
    visible: z.boolean(),
  }),
  strict({
    kind: z.literal('create-interactable'),
    definition: interactableRefSchema,
    quantity: z.number().int().positive().safe().default(1),
    location: interactableLocationSchema,
    enabled: z.boolean(),
    visible: z.boolean(),
    roomPresentation: z.enum(['resolve', 'none']).default('resolve'),
  }),
  strict({
    kind: z.literal('replace-configuration'),
    instance: sceneGameplayInstanceRefSchema,
    source: sceneInstanceConfigurationSourceSchema,
  }),
  strict({ kind: z.literal('clear-configuration'), instance: sceneGameplayInstanceRefSchema }),
  strict({
    kind: z.literal('retarget-room-exit'),
    room: roomRefSchema,
    exitId: entityIdSchema,
    target: roomRefSchema,
  }),
  strict({ kind: z.literal('destroy-instance'), instance: sceneGameplayInstanceRefSchema }),
]);

const commonRuntimeStep = {
  blockRollback: z.boolean().default(false).optional(),
  ...narrativeRefsField,
  id: entityIdSchema,
  label: z.string().min(1),
  enabled: z.boolean().default(true),
  condition: sceneConditionSchema.optional(),
  timeline: strict({
    trackId: entityIdSchema,
    startMs: z.number().int().nonnegative(),
    durationMs: z.number().int().nonnegative(),
  }),
  completionDependencies: z.array(entityIdSchema).default([]),
};
const safePoint = { autosaveSafePoint: z.boolean().default(false) };

export const sceneInputTypeValues = ['boolean', 'integer', 'number', 'string'] as const;
export const sceneDetachedOwnerValues = ['flow', 'active-room', 'runtime-session'] as const;
export const scenePresentationOwnerValues = [
  'invocation',
  'active-room',
  'runtime-session',
] as const;

export const sceneInputDefinitionSchema = strict({
  id: entityIdSchema,
  label: z.string().min(1),
  type: z.enum(sceneInputTypeValues),
  nullable: z.boolean(),
  defaultValue: runtimeScalarSchema.optional(),
});
export const sceneOutcomeDefinitionSchema = strict({
  id: entityIdSchema,
  label: z.string().min(1),
});
export const sceneInputBindingSchema = strict({
  inputId: entityIdSchema,
  value: runtimeScalarSchema,
});
export const sceneTerminalSchema = z.discriminatedUnion('kind', [
  strict({ kind: z.literal('return'), outcome: entityIdSchema.nullable() }),
  strict({
    kind: z.literal('continue-scene'),
    scene: sceneSceneRefSchema,
    inputs: z.array(sceneInputBindingSchema),
  }),
  strict({ kind: z.literal('continue-dialogue'), dialogue: sceneDialogueRefSchema }),
  strict({ kind: z.literal('release-to-exploration') }),
  strict({ kind: z.literal('complete-game') }),
]);

const setBackgroundStepSchema = strict({
  ...commonRuntimeStep,
  type: z.literal('set-background'),
  owner: z.enum(scenePresentationOwnerValues),
  asset: sceneAssetRefSchema.nullable(),
  materialApplication: materialApplicationSchema.nullable(),
  color: z.string().nullable(),
  fit: z.enum(sceneBackgroundFitValues),
  transition: z.enum(sceneBackgroundTransitionValues),
  durationMs: z.number().int().nonnegative(),
  waitForCompletion: z.boolean(),
  skippable: z.boolean(),
});
const actorCueStepSchema = strict({
  ...commonRuntimeStep,
  type: z.literal('actor-cue'),
  owner: z.enum(scenePresentationOwnerValues),
  slotId: entityIdSchema,
  character: sceneCharacterRefSchema,
  action: z.enum(sceneCharacterActionValues),
  profileId: entityIdSchema.nullable().optional(),
  poseId: entityIdSchema.nullable(),
  expressionId: entityIdSchema.nullable(),
  appearanceId: entityIdSchema.nullable().optional(),
  position: z.enum(sceneCharacterPositionValues),
  offset: strict({ x: z.number().finite(), y: z.number().finite() }),
  scale: z.number().finite().positive(),
  weight: expressionWeightSchema,
  transition: z.enum(sceneCharacterTransitionValues),
  durationMs: z.number().int().nonnegative(),
  waitForCompletion: z.boolean(),
  skippable: z.boolean(),
});
const callSceneStepSchema = strict({
  ...commonRuntimeStep,
  ...safePoint,
  type: z.literal('call-scene'),
  scene: sceneSceneRefSchema,
  inputs: z.array(sceneInputBindingSchema),
});
const startDetachedSceneStepSchema = strict({
  ...commonRuntimeStep,
  ...safePoint,
  type: z.literal('start-detached-scene'),
  scene: sceneSceneRefSchema,
  inputs: z.array(sceneInputBindingSchema),
  owner: z.enum(sceneDetachedOwnerValues),
});
const callDialogueStepSchema = strict({
  ...commonRuntimeStep,
  ...safePoint,
  type: z.literal('call-dialogue'),
  dialogue: sceneDialogueRefSchema,
  startBlockId: entityIdSchema.nullable(),
});
const resumeDialogueStepSchema = strict({
  ...commonRuntimeStep,
  ...safePoint,
  type: z.literal('resume-dialogue'),
});
const showTextStepSchema = strict({
  ...commonRuntimeStep,
  ...safePoint,
  type: z.literal('show-text'),
  seenTracking: z.enum(['normal', 'never']).default('normal').optional(),
  seenKey: z.string().min(1).optional(),
  text: sceneTextContentSchema,
  speaker: sceneCharacterRefSchema.nullable(),
  wait: z.enum(['input', 'immediate']),
});
const audioCueStepSchema = nativeOperation(
  'audio.cue-timing',
  strict({
    ...commonRuntimeStep,
    type: z.literal('audio-cue'),
    owner: z.enum(scenePresentationOwnerValues),
    asset: sceneAssetRefSchema.nullable(),
    purpose: z.enum(audioPurposeValues),
    action: z.enum(sceneAudioActionValues),
    lifetime: z.enum(audioLifetimeValues),
    pausePolicy: z.enum(audioPausePolicyValues),
    gain: z.number().finite().min(0).max(1),
    pan: z.number().finite().min(-1).max(1),
    spatialBinding: audioSpatialBindingSchema.nullable(),
    fadeMs: z.number().int().nonnegative(),
    waitForCompletion: z.boolean(),
    causality: z.enum(audioCausalityValues),
    synchronized: z.boolean(),
    skipBehavior: z.enum(audioSkipBehaviorValues),
    instanceId: entityIdSchema.nullable(),
    replacementGroup: entityIdSchema.nullable(),
    speaker: sceneCharacterRefSchema.nullable().optional(),
    speechSync: z.boolean().optional(),
    loopRange: audioLoopOverrideSchema.optional(),
    startMs: audioStartMsSchema.optional(),
    duck: z.boolean().optional(),
  }).superRefine(validateAudioCueTiming),
);
const audioFilterStepSchema = audioFilterMutationSchemaFor(
  {
    ...commonRuntimeStep,
    type: z.literal('audio-filter'),
    owner: z.enum(scenePresentationOwnerValues).default('invocation'),
  },
  audioFilterTargetSchema,
);
const setVariableStepSchema = strict({
  ...commonRuntimeStep,
  type: z.literal('set-variable'),
  variable: sceneVariableRefSchema,
  value: runtimeScalarSchema,
});
const gameplayEffectBatchStepSchema = strict({
  ...commonRuntimeStep,
  type: z.literal('gameplay-effect-batch'),
  operations: z.array(gameplayCommandSchema).min(1),
});
const runtimeWorldTransactionStepSchema = strict({
  ...commonRuntimeStep,
  type: z.literal('runtime-world-transaction'),
  operations: z.array(sceneRuntimeWorldOperationSchema).min(1),
});
const directedRoomChangeStepSchema = strict({
  ...commonRuntimeStep,
  type: z.literal('directed-room-change'),
  room: roomRefSchema,
});
const navigationAttemptStepSchema = strict({
  ...commonRuntimeStep,
  type: z.literal('navigation-attempt'),
  room: roomRefSchema,
  exitId: entityIdSchema,
});
const callInteractionStepSchema = strict({
  ...commonRuntimeStep,
  type: z.literal('call-interaction'),
  verb: verbRefSchema,
  bindings: z.array(strict({ slotId: entityIdSchema, subject: interactionSubjectSchema })),
});
const runLuaStepSchema = strict({
  ...commonRuntimeStep,
  ...safePoint,
  type: z.literal('run-lua'),
  source: z.string().min(1),
  additionalDependencies: luaExplicitDependenciesSchema.optional(),
  mayYield: z.boolean(),
});
const waitStepSchema = z.discriminatedUnion('waitKind', [
  strict({
    ...commonRuntimeStep,
    type: z.literal('wait'),
    waitKind: z.literal('duration'),
    durationMs: z.number().int().nonnegative(),
    skippable: z.boolean(),
  }),
  strict({
    ...commonRuntimeStep,
    type: z.literal('wait'),
    waitKind: z.literal('input'),
    skippable: z.boolean(),
  }),
  strict({
    ...commonRuntimeStep,
    type: z.literal('wait'),
    waitKind: z.literal('condition'),
    waitCondition: sceneConditionSchema,
    skippable: z.boolean(),
  }),
  strict({
    ...commonRuntimeStep,
    type: z.literal('wait'),
    waitKind: z.literal('operation'),
    eventId: entityIdSchema,
    skippable: z.boolean(),
  }),
  strict({
    ...commonRuntimeStep,
    type: z.literal('wait'),
    waitKind: z.literal('audio'),
    eventId: entityIdSchema,
    skippable: z.boolean(),
  }),
  strict({
    ...commonRuntimeStep,
    type: z.literal('wait'),
    waitKind: z.literal('layout-signal'),
    owner: z.enum(scenePresentationOwnerValues),
    slot: z.enum(['hud', 'dialogue-box', 'overlay', 'custom']),
    signalId: layoutContractIdSchema,
    skippable: z.boolean(),
  }),
  strict({
    ...commonRuntimeStep,
    type: z.literal('wait'),
    waitKind: z.literal('composition-signal'),
    owner: z.enum(['invocation', 'active-room']),
    target: z.discriminatedUnion('kind', [
      strict({
        kind: z.literal('instance'),
        slotId: entityIdSchema,
        address: strict({
          compositionInstances: z.array(z.array(entityIdSchema).min(1).max(128)).max(16),
          terminal: z.array(entityIdSchema).min(1).max(128),
        }),
      }),
      strict({ kind: z.literal('composition'), composition: compositionRefSchema }),
    ]),
    signalId: z
      .string()
      .min(1)
      .regex(/^[^./~]+$/u),
    skippable: z.boolean(),
  }),
  strict({
    ...commonRuntimeStep,
    type: z.literal('wait'),
    waitKind: z.literal('playback'),
    target: z.discriminatedUnion('kind', [
      strict({
        kind: z.literal('stage'),
        owner: z.enum(scenePresentationOwnerValues),
        target: strict({
          slotId: entityIdSchema,
          address: strict({
            compositionInstances: z.array(z.array(entityIdSchema).min(1).max(128)).max(16),
            terminal: z.array(entityIdSchema).min(1).max(128),
          }),
        }),
      }),
      strict({
        kind: z.literal('video-event'),
        eventId: entityIdSchema,
      }),
    ]),
    wait: playbackWaitSchema,
    skippable: z.boolean().default(true),
  }),
]);
const branchArmSchema = strict({
  id: entityIdSchema,
  condition: sceneConditionSchema,
  targetStepId: entityIdSchema,
});
const conditionalBranchStepSchema = strict({
  ...commonRuntimeStep,
  type: z.literal('conditional-branch'),
  branches: z.array(branchArmSchema),
  fallbackStepId: entityIdSchema,
});
const choiceOptionSchema = strict({
  id: entityIdSchema,
  seenTracking: z.enum(['normal', 'never']).default('normal').optional(),
  seenKey: z.string().min(1).optional(),
  label: sceneTextContentSchema,
  condition: sceneConditionSchema.optional(),
  effects: z.array(gameplayCommandSchema),
  targetStepId: entityIdSchema,
});
const choiceStepSchema = strict({
  ...commonRuntimeStep,
  ...safePoint,
  type: z.literal('choice'),
  prompt: sceneTextContentSchema.nullable(),
  options: z.array(choiceOptionSchema).min(1),
});
const layoutScaleOverridesSchema = strict({
  ui: z.enum(['inherit', 'ignore']).optional(),
  text: z.enum(['inherit', 'ignore']).optional(),
});
const setLayoutStepSchema = strict({
  ...commonRuntimeStep,
  type: z.literal('set-layout'),
  owner: z.enum(scenePresentationOwnerValues),
  layout: sceneLayoutRefSchema.nullable(),
  scaleOverrides: layoutScaleOverridesSchema.optional(),
  action: z.enum(sceneLayoutActionValues),
  slot: z.enum(sceneLayoutSlotValues),
  transition: z.enum(sceneLayoutTransitionValues),
  durationMs: z.number().int().nonnegative(),
  waitForCompletion: z.boolean(),
  skippable: z.boolean(),
});
const mountStageStepSchema = strict({
  ...commonRuntimeStep,
  type: z.literal('mount-stage'),
  owner: z.enum(scenePresentationOwnerValues),
  slotId: entityIdSchema,
  stage: stageRefSchema,
  ...stageMountOptionsShape,
});
const unmountStageStepSchema = strict({
  ...commonRuntimeStep,
  type: z.literal('unmount-stage'),
  owner: z.enum(scenePresentationOwnerValues),
  slotId: entityIdSchema,
});
const runStageActivityStepSchema = strict({
  ...commonRuntimeStep,
  type: z.literal('run-stage-activity'),
  stage: stageRefSchema,
  bounds: stageMountOptionsShape.bounds,
  inputs: z.record(
    z.string().min(1),
    z.union([
      strict({ literal: compositionSchemas.values.valueType }),
      strict({ globalProperty: variableRefSchema }),
      strict({ sceneInput: entityIdSchema }),
    ]),
  ),
  outcomes: z.record(
    z.string().min(1),
    strict({
      targetStepId: entityIdSchema,
      payloadProperty: variableRefSchema.optional(),
    }),
  ),
  onCancel: entityIdSchema.optional(),
  onFault: entityIdSchema.optional(),
});
const materialOccurrenceTargetSchema = z.discriminatedUnion('kind', [
  strict({ kind: z.literal('background') }),
  strict({
    kind: z.literal('actor'),
    slotId: entityIdSchema,
    layerId: entityIdSchema,
  }),
  strict({ kind: z.literal('layout'), slot: z.enum(sceneLayoutSlotValues) }),
  strict({ kind: z.literal('postprocess'), instanceId: entityIdSchema }),
]);
const materialParameterValueSchema = nativeOperation(
  'scene.material-value',
  plainShaderUniformValueSchema.refine(
    (value) => value !== null,
    'Occurrence Material Parameters require a concrete value.',
  ),
);
const materialParameterStepSchema = strict({
  ...commonRuntimeStep,
  type: z.literal('material-parameter'),
  owner: z.enum(scenePresentationOwnerValues),
  target: materialOccurrenceTargetSchema,
  material: sceneMaterialRefSchema,
  parameter: z.string().min(1),
  value: materialParameterValueSchema,
  transition: z.enum(['none', 'tween']),
  durationMs: z.number().int().nonnegative(),
  easing: z.enum(sceneMaterialEasingValues),
  clock: z.enum(sceneMaterialClockValues),
  waitForCompletion: z.boolean(),
  skippable: z.boolean(),
});
const postprocessEffectStepSchema = strict({
  ...commonRuntimeStep,
  type: z.literal('postprocess-effect'),
  owner: z.enum(scenePresentationOwnerValues),
  action: z.enum(['upsert', 'remove']),
  instanceId: entityIdSchema,
  materialApplication: materialApplicationSchema.nullable(),
  scope: z.enum(scenePostprocessScopeValues),
  order: z.number().int(),
  clock: z.enum(sceneMaterialClockValues),
});
const stageMotionTargetSchema = strict({
  slotId: entityIdSchema,
  address: strict({
    compositionInstances: z.array(z.array(entityIdSchema).min(1).max(128)).max(16),
    terminal: z.array(entityIdSchema).min(1).max(128),
  }),
});
const modelPlaybackTransformSchema = strict({
  position: z.tuple([z.number().finite(), z.number().finite(), z.number().finite()]).optional(),
  rotationDeg: z.tuple([z.number().finite(), z.number().finite(), z.number().finite()]).optional(),
  scale: z.tuple([z.number().finite(), z.number().finite(), z.number().finite()]).optional(),
});
const modelPlaybackStepSchema = nativeOperation(
  'spatial.model-playback-command',
  strict({
    ...commonRuntimeStep,
    type: z.literal('model-playback'),
    owner: z.enum(scenePresentationOwnerValues),
    target: stageMotionTargetSchema,
    action: z.enum([
      'play',
      'pause',
      'resume',
      'seek',
      'stop',
      'override-node',
      'clear-node-override',
      'set-layer',
      'set-morph-weight',
      'clear-morph-weight',
      'set-node-visibility',
      'clear-node-visibility',
      'set-gaze',
      'clear-gaze',
      'set-ik',
      'clear-ik',
      'set-expression',
    ]),
    clip: z.union([z.string().min(1), z.number().int().min(0).max(127)]).optional(),
    clipAsset: assetRefSchema.optional(),
    loopMode: z.enum(['once', 'loop', 'ping-pong']).optional(),
    clock: z.enum(['gameplay', 'ambient']).optional(),
    rate: z.number().finite().positive().max(64).optional(),
    paused: z.boolean().optional(),
    replace: z.boolean().optional(),
    seconds: z.number().finite().optional(),
    node: z.union([z.string().min(1), z.number().int().min(0).max(511)]).optional(),
    layer: z.number().int().min(0).max(7).optional(),
    mode: z.enum(['override', 'additive']).optional(),
    weight: z.number().finite().min(0).max(1).optional(),
    mask: z.array(z.string().min(1)).max(512).optional(),
    morphTarget: z.string().min(1).optional(),
    morphWeight: z.number().finite().min(-4).max(4).optional(),
    gaze: modelAuthoritativeGazeSchema.optional(),
    ik: z.array(modelIkCommandIntentSchema).min(1).max(4).optional(),
    expression: z.string().min(1).optional(),
    expressionWeight: z.number().finite().min(0).max(1).optional(),
    fadeMs: z.number().int().min(0).max(10000).optional(),
    visible: z.boolean().optional(),
    transform: modelPlaybackTransformSchema.optional(),
    additive: z.boolean().optional(),
  }).superRefine(validateModelPlaybackCommand),
);
const setCompositionInputsStepSchema = strict({
  ...commonRuntimeStep,
  type: z.literal('set-composition-inputs'),
  owner: z.enum(['invocation', 'active-room']),
  target: strict({
    slotId: entityIdSchema,
    address: strict({
      compositionInstances: z.array(z.array(entityIdSchema).min(1)).max(0),
      terminal: z.array(entityIdSchema).min(1).max(128),
    }),
  }),
  set: compositionSchemas.values.default({}),
  clear: z.array(z.string().min(1)).default([]),
  resetAll: z.boolean().default(false),
  durationMs: z
    .number()
    .int()
    .nonnegative()
    .default(0)
    .describe(
      'Eases the picture from the displayed value. Number, vector and color inputs ease. Other inputs, and inputs that reach a playback rate, switch at the start.',
    ),
  easing: z.enum(sceneMaterialEasingValues).default('linear'),
  clock: z.enum(['gameplay', 'unscaled']).default('gameplay'),
  skippable: z.boolean().default(true),
  await: z.boolean().default(false).describe('Waits until the easing ends.'),
});
const stageTransformVectorSchema = z.tuple([
  z.number().finite(),
  z.number().finite(),
  z.number().finite(),
]);
export const stageTransformClearValues = ['position', 'rotation', 'scale', 'lens'] as const;
export const cameraLensFields = ['zoom', 'fovDeg', 'verticalSize'] as const;
export type CameraLensField = (typeof cameraLensFields)[number];
const cameraLensSchema = strict({
  zoom: z.number().finite().positive().optional().describe('Canvas Camera zoom.'),
  fovDeg: z
    .number()
    .positive()
    .lt(180)
    .optional()
    .describe('Vertical field of view of a perspective Camera, in degrees.'),
  verticalSize: z
    .number()
    .finite()
    .positive()
    .optional()
    .describe('Vertical size of an orthographic Camera, in meters.'),
}).describe('Exactly one value, the one that the Camera projection uses.');
const stageLookAtSchema = strict({
  worldPoint: stageTransformVectorSchema.optional().describe('A fixed point in world space.'),
  node: strict({
    compositionInstances: z.array(z.array(entityIdSchema).min(1)).max(0),
    terminal: z.array(entityIdSchema).min(1).max(128),
  })
    .optional()
    .describe('A public Node of the same mounted Stage. The aim starts at its pivot.'),
  offset: stageTransformVectorSchema
    .optional()
    .describe('Moves the aim point in the local space of the target Node. Requires node.'),
  up: stageTransformVectorSchema
    .default([0, 1, 0])
    .describe('World direction that stays up. It cannot be zero or parallel to the aim.'),
}).describe(
  'Aims local -Z once at a point or Node of a World Stage. Only the resulting rotation is saved.',
);
export type StageLookAt = z.output<typeof stageLookAtSchema>;
const setStageTransformStepSchema = nativeOperation(
  'scene.stage-transform-change',
  strict({
    ...commonRuntimeStep,
    type: z.literal('set-stage-transform'),
    owner: z.enum(scenePresentationOwnerValues),
    target: strict({
      slotId: entityIdSchema,
      address: strict({
        compositionInstances: z.array(z.array(entityIdSchema).min(1)).max(0),
        terminal: z.array(entityIdSchema).min(1).max(128),
      }),
    }).describe('A public Node of the mounted Stage. Nodes inside a Composition are private.'),
    set: strict({
      position: stageTransformVectorSchema.optional(),
      rotationDeg: stageTransformVectorSchema
        .describe('YXZ degrees. A Canvas Node requires [0, 0, z].')
        .optional(),
      lookAt: stageLookAtSchema.optional(),
      scale: stageTransformVectorSchema.optional(),
      lens: cameraLensSchema.optional(),
    })
      .default({})
      .describe('Complete vectors relative to the parent Node, and the lens of a Camera.'),
    clear: z.array(z.enum(stageTransformClearValues)).default([]),
    resetAll: z
      .boolean()
      .default(false)
      .describe('Clears position, rotation and scale before the other changes. It keeps the lens.'),
    durationMs: z
      .number()
      .int()
      .nonnegative()
      .default(0)
      .describe('Eases the picture from the displayed transform. The new value is saved at once.'),
    easing: z.enum(sceneMaterialEasingValues).default('linear'),
    clock: z.enum(['gameplay', 'unscaled']).default('gameplay'),
    skippable: z.boolean().default(true),
    await: z.boolean().default(false).describe('Waits until the easing ends.'),
  }).superRefine((value, ctx) => {
    const sets = Object.keys(value.set).length > 0;
    if (!sets && value.clear.length === 0 && !value.resetAll)
      ctx.addIssue({
        code: 'custom',
        path: ['set'],
        message: 'Set, clear or reset at least one transform channel.',
      });
    if (value.set.lens && Object.keys(value.set.lens).length !== 1)
      ctx.addIssue({
        code: 'custom',
        path: ['set', 'lens'],
        message: 'Set exactly one of zoom, fovDeg or verticalSize.',
      });
    const aim = value.set.lookAt;
    if (aim) {
      if (value.set.rotationDeg)
        ctx.addIssue({
          code: 'custom',
          path: ['set', 'lookAt'],
          message: 'Set either rotationDeg or lookAt, not both.',
        });
      if (Boolean(aim.worldPoint) === Boolean(aim.node))
        ctx.addIssue({
          code: 'custom',
          path: ['set', 'lookAt'],
          message: 'Set exactly one of worldPoint or node.',
        });
      if (aim.offset && !aim.node)
        ctx.addIssue({
          code: 'custom',
          path: ['set', 'lookAt', 'offset'],
          message: 'Only a lookAt node accepts an offset.',
        });
      if (aim.up.every((axis) => axis === 0))
        ctx.addIssue({
          code: 'custom',
          path: ['set', 'lookAt', 'up'],
          message: 'Up must be a nonzero direction.',
        });
    }
    value.clear.forEach((channel, index) => {
      if (value.clear.indexOf(channel) !== index)
        ctx.addIssue({
          code: 'custom',
          path: ['clear', index],
          message: `Transform channel ${channel} is cleared twice.`,
        });
      if (
        value.set[channel === 'rotation' ? 'rotationDeg' : channel] ||
        (channel === 'rotation' && aim)
      )
        ctx.addIssue({
          code: 'custom',
          path: ['clear', index],
          message: `Transform channel ${channel} cannot be both set and cleared.`,
        });
    });
  }),
);
const setCameraLensStepSchema = nativeOperation(
  'scene.camera-lens-change',
  strict({
    ...commonRuntimeStep,
    type: z.literal('set-camera-lens'),
    owner: z.enum(scenePresentationOwnerValues),
    target: strict({
      slotId: entityIdSchema,
      address: strict({
        compositionInstances: z.array(z.array(entityIdSchema).min(1)).max(0),
        terminal: z.array(entityIdSchema).min(1).max(128),
      }),
    }).describe('A public Camera Node of the mounted Stage. No output needs to show it.'),
    set: cameraLensSchema.optional(),
    clear: z.literal(true).optional().describe('Removes the saved lens.'),
    durationMs: z
      .number()
      .int()
      .nonnegative()
      .default(0)
      .describe('Eases the picture from the displayed lens. The new value is saved at once.'),
    easing: z.enum(sceneMaterialEasingValues).default('linear'),
    clock: z.enum(['gameplay', 'unscaled']).default('gameplay'),
    skippable: z.boolean().default(true),
    await: z.boolean().default(false).describe('Waits until the easing ends.'),
  }).superRefine((value, ctx) => {
    if ((value.set === undefined) === (value.clear === undefined))
      ctx.addIssue({
        code: 'custom',
        path: [value.set ? 'clear' : 'set'],
        message: 'Set one lens value or clear the lens.',
      });
    if (value.set && Object.keys(value.set).length !== 1)
      ctx.addIssue({
        code: 'custom',
        path: ['set'],
        message: 'Set exactly one of zoom, fovDeg or verticalSize.',
      });
  }),
);
export const cameraSelectionOwnerValues = [
  'invocation',
  'active-room',
  'continuous',
  'runtime-session',
] as const;
const setStageCameraStepSchema = nativeOperation(
  'scene.stage-camera-selection',
  strict({
    ...commonRuntimeStep,
    type: z.literal('set-stage-camera'),
    owner: z.enum(scenePresentationOwnerValues),
    target: strict({
      slotId: entityIdSchema,
      output: entityIdSchema
        .optional()
        .describe('A viewport ID or surface name. Omitted, the first authored viewport.'),
    }),
    selectionOwner: z
      .enum(cameraSelectionOwnerValues)
      .default('invocation')
      .describe(
        'How long the selection lasts. It ends with this owner or when the Stage unmounts.',
      ),
    camera: strict({
      compositionInstances: z.array(z.array(entityIdSchema).min(1)).max(0),
      terminal: z.array(entityIdSchema).min(1).max(128),
    })
      .optional()
      .describe('A public Camera Node of the mounted Stage.'),
    clear: z.literal(true).optional().describe("Removes the selection owner's choice."),
    durationMs: z
      .number()
      .int()
      .nonnegative()
      .default(0)
      .describe('Blends this output from its displayed view. The new selection is saved at once.'),
    easing: z.enum(sceneMaterialEasingValues).default('linear'),
    clock: z.enum(['gameplay', 'unscaled']).default('gameplay'),
    skippable: z.boolean().default(true),
    await: z.boolean().default(false).describe('Waits until the blend ends.'),
  }).superRefine((value, ctx) => {
    if ((value.camera === undefined) === (value.clear === undefined))
      ctx.addIssue({
        code: 'custom',
        path: [value.camera ? 'clear' : 'camera'],
        message: 'Name a Camera or clear the selection.',
      });
    const session = value.owner === 'runtime-session';
    if (
      value.selectionOwner !== 'invocation' &&
      (value.selectionOwner === 'runtime-session') !== session
    )
      ctx.addIssue({
        code: 'custom',
        path: ['selectionOwner'],
        message: session
          ? 'A Session mount accepts only an invocation or Session selection.'
          : 'A Session selection requires a Session mount.',
      });
  }),
);
const setStageLightStepSchema = strict({
  ...commonRuntimeStep,
  type: z.literal('set-stage-light'),
  owner: z.enum(scenePresentationOwnerValues),
  target: stageMotionTargetSchema,
  patch: spatialLightPatchSchema,
});
const setStageParametersStepSchema = strict({
  ...commonRuntimeStep,
  type: z.literal('set-stage-parameters'),
  owner: z.enum(scenePresentationOwnerValues),
  target: stageMotionTargetSchema,
  patch: stageParameterPatchSchema,
});
const setStageAudioPlayingStepSchema = strict({
  ...commonRuntimeStep,
  type: z.literal('set-stage-audio-playing'),
  owner: z.enum(scenePresentationOwnerValues),
  target: stageMotionTargetSchema,
  playing: z.boolean().nullable().describe('null clears the saved override.'),
});
const setStageAudioLoopRangeStepSchema = strict({
  ...commonRuntimeStep,
  type: z.literal('set-stage-audio-loop-range'),
  owner: z.enum(scenePresentationOwnerValues),
  target: stageMotionTargetSchema,
  loopRange: audioLoopOverrideSchema
    .nullable()
    .describe("inherit uses the Asset's markers. null clears the saved override."),
});
const injectStageImpulseStepSchema = strict({
  ...commonRuntimeStep,
  type: z.literal('inject-stage-impulse'),
  owner: z.enum(scenePresentationOwnerValues),
  target: stageMotionTargetSchema,
  impulse: stageImpulseSchema,
});
const triggerStageAudioStepSchema = strict({
  ...commonRuntimeStep,
  type: z.literal('trigger-stage-audio'),
  owner: z.enum(scenePresentationOwnerValues),
  target: stageMotionTargetSchema,
});
const setParticleEmittingStepSchema = strict({
  ...commonRuntimeStep,
  type: z.literal('set-particle-emitting'),
  owner: z.enum(scenePresentationOwnerValues),
  target: stageMotionTargetSchema,
  emitting: z.boolean().nullable().describe('null clears the saved override.'),
});
const triggerParticleBurstStepSchema = strict({
  ...commonRuntimeStep,
  type: z.literal('trigger-particle-burst'),
  owner: z.enum(scenePresentationOwnerValues),
  target: stageMotionTargetSchema,
  count: z.number().int().min(1).max(65536),
});
const stageMotionStepSchema = z.discriminatedUnion('mode', [
  strict({
    ...commonRuntimeStep,
    type: z.literal('stage-motion'),
    owner: z.enum(scenePresentationOwnerValues),
    target: stageMotionTargetSchema,
    mode: z.literal('ambient'),
    action: z.enum(['set', 'disable', 'clear']),
    entry: entityIdSchema
      .optional()
      .describe(
        'Ambient Motion Entry of the Node. Set requires it, and adds the entry if the Node has none with this ID. Disable and clear without it affect every entry.',
      ),
    track: stageMotionTrackRefSchema.nullable(),
    enabled: z.boolean().default(true),
    playbackRate: z.number().finite().positive().max(64).default(1),
  }),
  strict({
    ...commonRuntimeStep,
    type: z.literal('stage-motion'),
    owner: z.enum(scenePresentationOwnerValues),
    target: stageMotionTargetSchema,
    mode: z.literal('once'),
    track: stageMotionTrackRefSchema,
    persistence: z.enum(['commit', 'transient']),
    await: z.boolean(),
    skippable: z.boolean(),
    clock: z.enum(['gameplay', 'unscaled']),
    playbackRate: z.number().finite().positive().max(64).default(1),
  }),
]);
export const cinematicFitModeValues = ['fit', 'fill', 'stretch'] as const;
export const cinematicSkipPolicyValues = ['always', 'after-viewed', 'never'] as const;
const cinematicColorRegex = /^#(?:[0-9a-fA-F]{6}|[0-9a-fA-F]{8})$/;
const playVideoStepSchema = strict({
  ...commonRuntimeStep,
  type: z.literal('play-video'),
  owner: z.enum(scenePresentationOwnerValues).default('invocation'),
  video: sceneAssetRefSchema,
  audioSource: z.enum(cinematicAudioSourceValues).default('embedded'),
  audioAsset: sceneAssetRefSchema.nullable().optional(),
  volume: z.number().finite().min(0).max(1).default(1),
  muted: z.boolean().default(false),
  backgroundAudioMix: z.enum(cinematicBackgroundAudioMixValues).default('pause'),
  waitForCompletion: z.boolean().default(true),
  fit: z.enum(cinematicFitModeValues).default('fit'),
  targetRect: imageNormalizedRectSchema.nullable().default(null),
  background: z.string().regex(cinematicColorRegex).nullable().default('#000000'),
  skipPolicy: z.enum(cinematicSkipPolicyValues).default('always'),
  allowPlayerControls: z.boolean().default(true),
  order: z.number().int().min(-2_147_483_648).max(2_147_483_647).default(0),
});
const transitionGroupChildSchema = z.discriminatedUnion('type', [
  strict({
    id: entityIdSchema,
    type: z.literal('set-background'),
    asset: sceneAssetRefSchema.nullable(),
    materialApplication: materialApplicationSchema.nullable(),
    color: z.string().nullable(),
    fit: z.enum(sceneBackgroundFitValues),
  }),
  strict({ id: entityIdSchema, type: z.literal('clear-background') }),
  strict({
    id: entityIdSchema,
    type: z.literal('actor-cue'),
    slotId: entityIdSchema,
    character: sceneCharacterRefSchema,
    action: z.enum(sceneCharacterActionValues),
    profileId: entityIdSchema.nullable().optional(),
    poseId: entityIdSchema.nullable(),
    expressionId: entityIdSchema.nullable(),
    appearanceId: entityIdSchema.nullable().optional(),
    position: z.enum(sceneCharacterPositionValues),
    offset: strict({ x: z.number().finite(), y: z.number().finite() }),
    scale: z.number().finite().positive(),
    weight: expressionWeightSchema,
  }),
  strict({
    id: entityIdSchema,
    type: z.literal('set-layout'),
    layout: sceneLayoutRefSchema.nullable(),
    scaleOverrides: layoutScaleOverridesSchema.optional(),
    action: z.enum(sceneLayoutActionValues),
    slot: z.enum(sceneLayoutSlotValues),
  }),
]);
const transitionGroupStepSchema = strict({
  ...commonRuntimeStep,
  type: z.literal('transition-group'),
  owner: z.enum(scenePresentationOwnerValues),
  transitionKind: z.enum(sceneTransitionKindValues),
  durationMs: z.number().int().nonnegative(),
  color: z.string().nullable(),
  waitForCompletion: z.boolean(),
  skippable: z.boolean(),
  children: z.array(transitionGroupChildSchema).min(1),
});
const commentStepSchema = strict({
  ...narrativeRefsField,
  id: entityIdSchema,
  label: z.string().min(1),
  type: z.literal('comment'),
  text: z.string(),
  timeline: strict({
    trackId: entityIdSchema,
    startMs: z.number().int().nonnegative(),
    durationMs: z.number().int().nonnegative(),
  }),
});

export const sceneStepDataSchema = z.discriminatedUnion('type', [
  setBackgroundStepSchema,
  actorCueStepSchema,
  callSceneStepSchema,
  startDetachedSceneStepSchema,
  callDialogueStepSchema,
  resumeDialogueStepSchema,
  showTextStepSchema,
  audioCueStepSchema,
  audioFilterStepSchema,
  setVariableStepSchema,
  gameplayEffectBatchStepSchema,
  runtimeWorldTransactionStepSchema,
  directedRoomChangeStepSchema,
  navigationAttemptStepSchema,
  callInteractionStepSchema,
  runLuaStepSchema,
  waitStepSchema,
  conditionalBranchStepSchema,
  choiceStepSchema,
  setLayoutStepSchema,
  mountStageStepSchema,
  unmountStageStepSchema,
  runStageActivityStepSchema,
  materialParameterStepSchema,
  postprocessEffectStepSchema,
  stageMotionStepSchema,
  setCompositionInputsStepSchema,
  setStageTransformStepSchema,
  setCameraLensStepSchema,
  setStageCameraStepSchema,
  setStageLightStepSchema,
  setStageParametersStepSchema,
  setStageAudioPlayingStepSchema,
  setStageAudioLoopRangeStepSchema,
  triggerStageAudioStepSchema,
  setParticleEmittingStepSchema,
  triggerParticleBurstStepSchema,
  injectStageImpulseStepSchema,
  strict({
    ...commonRuntimeStep,
    type: z.literal('stage-playback'),
    owner: z.enum(scenePresentationOwnerValues),
    target: stageMotionTargetSchema,
    command: stagePlaybackCommandSchema,
    wait: playbackWaitSchema.nullable().optional(),
  }),
  strict({
    ...commonRuntimeStep,
    type: z.literal('video-playback'),
    eventId: entityIdSchema,
    command: videoPlaybackCommandSchema,
    wait: playbackWaitSchema.nullable().optional(),
  }),
  modelPlaybackStepSchema,
  playVideoStepSchema,
  transitionGroupStepSchema,
  commentStepSchema,
]);

export const sceneStageSchema = z.discriminatedUnion('kind', [
  strict({ kind: z.literal('inherited') }),
  strict({ kind: z.literal('staged-room'), room: sceneRoomRefSchema }),
  strict({
    kind: z.literal('blank'),
    background: strict({
      asset: sceneAssetRefSchema.nullable(),
      materialApplication: materialApplicationSchema.nullable(),
      color: z.string().nullable(),
      fit: z.enum(sceneBackgroundFitValues),
    }),
    layout: sceneLayoutRefSchema.nullable(),
  }),
]);

export const sceneDataSchema = withSchemaDocumentation(
  strict({
    kind: z.literal('scene'),
    displayName: z.string(),
    stage: sceneStageSchema,
    inputs: z.array(sceneInputDefinitionSchema),
    outcomes: z.array(sceneOutcomeDefinitionSchema),
    events: z.array(sceneStepDataSchema).min(1),
    terminal: sceneTerminalSchema,
  }),
  {
    constraints: [
      'Scene Event completionDependencies may name only earlier enabled non-comment Events.',
      'gameplay-effect-batch operations use GameplayCommand shape but do not admit call-scene, call-dialogue, present-inventory, navigate-exit, change-room, notify, or run-lua commands.',
      'Choice option effects use GameplayCommand shape but do not admit call-scene, call-dialogue, present-inventory, navigate-exit, change-room, or notify; nested run-lua is forbidden, and commands that create/split/exact-transfer identities cannot bind command results across the yielding Choice boundary.',
    ],
  },
);

export type SceneAssetRef = z.infer<typeof sceneAssetRefSchema>;
export type SceneCharacterRef = z.infer<typeof sceneCharacterRefSchema>;
export type SceneDialogueRef = z.infer<typeof sceneDialogueRefSchema>;
export type SceneLayoutRef = z.infer<typeof sceneLayoutRefSchema>;
export type SceneVariableRef = z.infer<typeof sceneVariableRefSchema>;
export type SceneInputDefinition = z.infer<typeof sceneInputDefinitionSchema>;
export type SceneOutcomeDefinition = z.infer<typeof sceneOutcomeDefinitionSchema>;
export type SceneInputBinding = z.infer<typeof sceneInputBindingSchema>;
export type SceneTerminal = z.infer<typeof sceneTerminalSchema>;
export type SceneConditionData = z.infer<typeof sceneConditionSchema>;
export type SceneTransitionGroupChildData = z.infer<typeof transitionGroupChildSchema>;
export type SceneStepData = z.infer<typeof sceneStepDataSchema>;
export type SceneStageData = z.infer<typeof sceneStageSchema>;
export type SceneData = z.infer<typeof sceneDataSchema>;

export interface SceneSchemaDiagnostic {
  severity: 'error' | 'warning' | 'info';
  path: string;
  message: string;
  category?: string;
}
const diagnostic = (
  path: string,
  message: string,
  severity: SceneSchemaDiagnostic['severity'] = 'error',
): SceneSchemaDiagnostic => ({ severity, path, message, category: 'Scenes' });

export function parseSceneData(value: unknown): SceneData | null {
  const parsed = sceneDataSchema.safeParse(value);
  return parsed.success ? parsed.data : null;
}

function buildDefaultSceneStep(type: SceneStepType, label?: string): SceneStepData {
  const id = type === 'comment' ? 'start' : type;
  const common = {
    id,
    type,
    label: label ?? type.replaceAll('-', ' '),
    enabled: true,
    blockRollback: false,
    timeline: { trackId: 'main', startMs: 0, durationMs: 0 },
    completionDependencies: [],
  };
  switch (type) {
    case 'set-background':
      return {
        ...common,
        type,
        owner: 'invocation',
        asset: null,
        materialApplication: null,
        color: null,
        fit: 'cover',
        transition: 'none',
        durationMs: 0,
        waitForCompletion: false,
        skippable: true,
      };
    case 'actor-cue':
      return {
        ...common,
        type,
        owner: 'invocation',
        slotId: 'actor',
        character: sceneCharacterRef('character'),
        action: 'show',
        profileId: null,
        poseId: null,
        expressionId: null,
        appearanceId: null,
        position: 'center',
        offset: { x: 0, y: 0 },
        scale: 1,
        transition: 'none',
        durationMs: 0,
        waitForCompletion: false,
        skippable: true,
      };
    case 'call-scene':
      return {
        ...common,
        type,
        scene: sceneSceneRef('scene'),
        inputs: [],
        autosaveSafePoint: false,
      };
    case 'start-detached-scene':
      return {
        ...common,
        type,
        scene: sceneSceneRef('scene'),
        inputs: [],
        owner: 'flow',
        autosaveSafePoint: false,
      };
    case 'call-dialogue':
      return {
        ...common,
        type,
        dialogue: sceneDialogueRef('dialogue'),
        startBlockId: null,
        autosaveSafePoint: false,
      };
    case 'resume-dialogue':
      return { ...common, type, autosaveSafePoint: true };
    case 'show-text':
      return {
        ...common,
        type,
        seenTracking: 'normal',
        text: inlineTextContent(),
        speaker: null,
        wait: 'input',
        autosaveSafePoint: true,
      };
    case 'audio-cue':
      return {
        ...common,
        type,
        owner: 'invocation',
        asset: null,
        purpose: 'sound-effect',
        action: 'play',
        lifetime: 'one-shot',
        pausePolicy: 'gameplay',
        gain: 1,
        pan: 0,
        spatialBinding: null,
        fadeMs: 0,
        waitForCompletion: false,
        causality: 'disposable',
        synchronized: false,
        skipBehavior: 'suppress',
        instanceId: null,
        replacementGroup: null,
      };
    case 'audio-filter':
      return {
        ...common,
        type,
        owner: 'invocation',
        action: 'upsert',
        target: { kind: 'bus', purpose: 'music' },
        filterKind: 'low-pass',
        params: { cutoffHz: 1000, order: 2, wet: 1 },
        fadeMs: 0,
      };
    case 'set-variable':
      return { ...common, type, variable: sceneVariableRef('variable'), value: false };
    case 'gameplay-effect-batch':
      return {
        ...common,
        type,
        operations: [
          {
            id: 'set-global-property',
            kind: 'set-global-property',
            variable: sceneVariableRef('variable'),
            value: false,
          },
        ],
      };
    case 'runtime-world-transaction':
      return {
        ...common,
        type,
        operations: [
          {
            kind: 'retarget-room-exit',
            room: sceneRoomRef('room'),
            exitId: 'exit',
            target: sceneRoomRef('target-room'),
          },
        ],
      };
    case 'directed-room-change':
      return { ...common, type, room: sceneRoomRef('room') };
    case 'navigation-attempt':
      return { ...common, type, room: sceneRoomRef('room'), exitId: 'exit' };
    case 'call-interaction':
      return {
        ...common,
        type,
        verb: { $ref: { collection: 'verbs', id: 'verb' } },
        bindings: [],
      };
    case 'run-lua':
      return { ...common, type, source: '-- Lua', mayYield: true, autosaveSafePoint: false };
    case 'wait':
      return { ...common, type, waitKind: 'duration', durationMs: 1000, skippable: true };
    case 'conditional-branch':
      return { ...common, type, branches: [], fallbackStepId: 'start' };
    case 'choice':
      return {
        ...common,
        type,
        prompt: null,
        options: [
          {
            id: 'option',
            label: inlineTextContent('Option'),
            seenTracking: 'normal',
            effects: [],
            targetStepId: 'start',
          },
        ],
        autosaveSafePoint: true,
      };
    case 'set-layout':
      return {
        ...common,
        type,
        owner: 'invocation',
        layout: null,
        action: 'hide',
        slot: 'overlay',
        transition: 'none',
        durationMs: 0,
        waitForCompletion: false,
        skippable: true,
      };
    case 'mount-stage':
      return {
        ...common,
        type,
        owner: 'invocation',
        slotId: 'overlay',
        stage: { $ref: { collection: 'stages', id: 'stage' } },
      };
    case 'unmount-stage':
      return { ...common, type, owner: 'invocation', slotId: 'overlay' };
    case 'run-stage-activity':
      return {
        ...common,
        type,
        stage: { $ref: { collection: 'stages', id: 'stage' } },
        inputs: {},
        outcomes: {},
      };
    case 'material-parameter':
      return {
        ...common,
        type,
        owner: 'invocation',
        target: { kind: 'background' },
        material: sceneMaterialRef('material'),
        parameter: 'u_effect',
        value: 0,
        transition: 'none',
        durationMs: 0,
        easing: 'linear',
        clock: 'gameplay',
        waitForCompletion: false,
        skippable: true,
      };
    case 'postprocess-effect':
      return {
        ...common,
        type,
        owner: 'invocation',
        action: 'remove',
        instanceId: 'effect',
        materialApplication: null,
        scope: 'world',
        order: 0,
        clock: 'gameplay',
      };
    case 'set-composition-inputs':
      return {
        ...common,
        type,
        owner: 'invocation',
        target: { slotId: 'default', address: { compositionInstances: [], terminal: ['node'] } },
        set: {},
        clear: [],
        resetAll: true,
        durationMs: 0,
        easing: 'linear',
        clock: 'gameplay',
        skippable: true,
        await: false,
      };
    case 'set-stage-transform':
      return {
        ...common,
        type,
        owner: 'active-room',
        target: { slotId: 'default', address: { compositionInstances: [], terminal: ['node'] } },
        set: { position: [0, 0, 0] },
        clear: [],
        resetAll: false,
        durationMs: 0,
        easing: 'linear',
        clock: 'gameplay',
        skippable: true,
        await: false,
      };
    case 'set-camera-lens':
      return {
        ...common,
        type,
        owner: 'active-room',
        target: { slotId: 'default', address: { compositionInstances: [], terminal: ['camera'] } },
        clear: true,
        durationMs: 0,
        easing: 'linear',
        clock: 'gameplay',
        skippable: true,
        await: false,
      };
    case 'set-stage-camera':
      return {
        ...common,
        type,
        owner: 'active-room',
        target: { slotId: 'default' },
        selectionOwner: 'invocation',
        camera: { compositionInstances: [], terminal: ['camera'] },
        durationMs: 0,
        easing: 'linear',
        clock: 'gameplay',
        skippable: true,
        await: false,
      };
    case 'set-stage-light':
      return {
        ...common,
        type,
        owner: 'active-room',
        target: { slotId: 'default', address: { compositionInstances: [], terminal: ['light'] } },
        patch: { enabled: true },
      };
    case 'set-stage-parameters':
      return {
        ...common,
        type,
        owner: 'active-room',
        target: { slotId: 'default', address: { compositionInstances: [], terminal: ['node'] } },
        patch: {},
      };
    case 'set-stage-audio-playing':
      return {
        ...common,
        type,
        owner: 'active-room',
        target: { slotId: 'default', address: { compositionInstances: [], terminal: ['node'] } },
        playing: true,
      };
    case 'set-stage-audio-loop-range':
      return {
        ...common,
        type,
        owner: 'active-room',
        target: { slotId: 'default', address: { compositionInstances: [], terminal: ['node'] } },
        loopRange: 'inherit',
      };
    case 'inject-stage-impulse':
      return {
        ...common,
        type,
        owner: 'active-room',
        target: { slotId: 'default', address: { compositionInstances: [], terminal: ['node'] } },
        impulse: { kind: 'simulation', u: 0.5, v: 0.5, radius: 0.08, strength: 0.05 },
      };
    case 'trigger-stage-audio':
      return {
        ...common,
        type,
        owner: 'active-room',
        target: { slotId: 'default', address: { compositionInstances: [], terminal: ['node'] } },
      };
    case 'set-particle-emitting':
      return {
        ...common,
        type,
        owner: 'active-room',
        target: { slotId: 'default', address: { compositionInstances: [], terminal: ['node'] } },
        emitting: true,
      };
    case 'trigger-particle-burst':
      return {
        ...common,
        type,
        owner: 'active-room',
        target: { slotId: 'default', address: { compositionInstances: [], terminal: ['node'] } },
        count: 1,
      };
    case 'stage-playback':
      return {
        ...common,
        type,
        owner: 'active-room',
        target: { slotId: 'default', address: { compositionInstances: [], terminal: ['node'] } },
        command: { action: 'play' },
      };
    case 'video-playback':
      return {
        ...common,
        type,
        eventId: 'play-video',
        command: { action: 'pause' },
      };
    case 'model-playback':
      return {
        ...common,
        type,
        owner: 'active-room',
        target: { slotId: 'default', address: { compositionInstances: [], terminal: ['node'] } },
        action: 'stop',
      };
    case 'play-video':
      return {
        ...common,
        type,
        owner: 'invocation',
        video: { $ref: { collection: 'assets', id: 'video' } },
        audioSource: 'embedded',
        audioAsset: null,
        volume: 1,
        muted: false,
        backgroundAudioMix: 'pause',
        waitForCompletion: true,
        fit: 'fit',
        targetRect: null,
        background: '#000000',
        skipPolicy: 'always',
        allowPlayerControls: true,
        order: 0,
      };
    case 'stage-motion':
      return {
        ...common,
        type,
        owner: 'invocation',
        target: { slotId: 'default', address: { compositionInstances: [], terminal: ['node'] } },
        mode: 'ambient',
        action: 'clear',
        track: null,
        enabled: true,
        playbackRate: 1,
      };
    case 'transition-group':
      return {
        ...common,
        type,
        owner: 'invocation',
        transitionKind: 'fade',
        durationMs: 1000,
        color: null,
        waitForCompletion: true,
        skippable: true,
        children: [
          {
            id: 'background',
            type: 'set-background',
            asset: null,
            materialApplication: null,
            color: '#0f172a',
            fit: 'cover',
          },
        ],
      };
    case 'comment':
      return {
        id,
        type,
        label: label ?? 'Start',
        text: '',
        timeline: { trackId: 'notes', startMs: 0, durationMs: 0 },
      };
  }
}

export function defaultSceneStep<T extends SceneStepType = 'comment'>(
  type: T = 'comment' as T,
  label?: string,
): Extract<SceneStepData, { type: T }> {
  return buildDefaultSceneStep(type, label) as Extract<SceneStepData, { type: T }>;
}

export function defaultSceneData(label = 'Scene'): SceneData {
  return {
    kind: 'scene',
    displayName: label,
    stage: {
      kind: 'blank',
      background: { asset: null, materialApplication: null, color: '#0f172a', fit: 'cover' },
      layout: null,
    },
    inputs: [],
    outcomes: [],
    events: [defaultSceneStep()],
    terminal: { kind: 'complete-game' },
  };
}

export function isSceneRecord(
  record: AuthoringRecordBase | undefined | null,
): record is AuthoringRecordBase & { data: SceneData } {
  return !!record && parseSceneData(record.data) !== null;
}
export const sceneAssetRef = (id: string) => ({ $ref: { collection: 'assets' as const, id } });
export const sceneMaterialRef = (id: string) => ({
  $ref: { collection: 'materials' as const, id },
});
export const sceneCharacterRef = (id: string) => ({
  $ref: { collection: 'characters' as const, id },
});
export const sceneDialogueRef = (id: string) => ({
  $ref: { collection: 'dialogues' as const, id },
});
export const sceneLayoutRef = (id: string) => ({ $ref: { collection: 'layouts' as const, id } });
export const sceneVariableRef = (id: string) => ({
  $ref: { collection: 'variables' as const, id },
});
export const sceneRoomRef = (id: string) => ({ $ref: { collection: 'rooms' as const, id } });
export const sceneSceneRef = (id: string) => ({ $ref: { collection: 'scenes' as const, id } });

export function validateSceneData(
  project: AuthoringProject,
  sceneId: string,
  record: AuthoringRecordBase,
): SceneSchemaDiagnostic[] {
  const base = `/scenes/${sceneId}/data`;
  const parsed = sceneDataSchema.safeParse(record.data);
  if (!parsed.success)
    return parsed.error.issues.map((issue) =>
      diagnostic(`${base}/${issue.path.join('/')}`, issue.message),
    );
  const data = parsed.data;
  const diagnostics: SceneSchemaDiagnostic[] = [];
  const ids = new Set<string>();
  const requireRecord = (collection: keyof AuthoringProject, id: string, path: string) => {
    const value = project[collection];
    if (typeof value !== 'object' || value === null || !(id in value))
      diagnostics.push(diagnostic(path, `Missing ${String(collection)} record '${id}'.`));
  };
  const validateVariableValue = (variableId: string, value: unknown, path: string) => {
    const result = validateVariableRuntimeValue(project, variableId, value);
    if (!result.ok) diagnostics.push(diagnostic(path, result.message));
  };
  const validateCondition = (condition: SceneConditionData | undefined, path: string) => {
    if (condition) diagnostics.push(...validateSharedCondition(project, condition, path));
  };
  const validateSceneGameplayCommands = (
    commands: readonly GameplayCommand[],
    commandsPath: string,
    context: 'batch' | 'choice',
  ) => {
    const commandIds = new Set<string>();
    const validateCommands = (
      nested: readonly GameplayCommand[],
      nestedPath: string,
      topLevel: boolean,
    ) => {
      nested.forEach((command, commandIndex) => {
        const commandPath = `${nestedPath}/${commandIndex}`;
        if (commandIds.has(command.id))
          diagnostics.push(
            diagnostic(`${commandPath}/id`, `Duplicate Gameplay Command ID '${command.id}'.`),
          );
        commandIds.add(command.id);
        if (
          command.kind === 'call-scene' ||
          command.kind === 'call-dialogue' ||
          command.kind === 'present-inventory' ||
          command.kind === 'navigate-exit' ||
          command.kind === 'change-room' ||
          command.kind === 'notify' ||
          (command.kind === 'run-lua' && (context !== 'choice' || !topLevel))
        )
          diagnostics.push(
            diagnostic(
              `${commandPath}/kind`,
              `Gameplay Command '${command.kind}' is not admitted in this Scene mutation context.`,
            ),
          );
        if (
          context === 'choice' &&
          ((command.kind === 'create-room' && command.result !== undefined) ||
            (command.kind === 'create-character' && command.result !== undefined) ||
            (command.kind === 'create-interactable' && command.result !== undefined) ||
            (command.kind === 'split-quantity' && command.result !== undefined) ||
            (command.kind === 'transfer-quantity' &&
              command.mode === 'exact' &&
              command.result !== undefined))
        )
          diagnostics.push(
            diagnostic(
              `${commandPath}/result`,
              'Scene Choice Gameplay Commands cannot bind command results across a yielding choice effect program.',
            ),
          );
        if (command.kind === 'set-global-property')
          validateVariableValue(command.variable.$ref.id, command.value, `${commandPath}/value`);
        if (
          command.kind === 'unset-global-property' &&
          !project.variables[command.variable.$ref.id]
        )
          diagnostics.push(
            diagnostic(
              `${commandPath}/variable/$ref`,
              `Missing variable '${command.variable.$ref.id}'.`,
            ),
          );
        if (command.kind === 'if') {
          diagnostics.push(
            ...validateSharedCondition(project, command.condition, `${commandPath}/condition`).map(
              (item) => ({ ...item, category: 'Scenes' as const }),
            ),
          );
          validateCommands(command.then, `${commandPath}/then`, false);
          validateCommands(command.else, `${commandPath}/else`, false);
        }
      });
    };
    validateCommands(commands, commandsPath, true);
  };
  const sceneInputAccepts = (input: SceneInputDefinition, value: unknown) => {
    if (value === null) return input.nullable;
    switch (input.type) {
      case 'boolean':
        return typeof value === 'boolean';
      case 'integer':
        return typeof value === 'number' && Number.isInteger(value);
      case 'number':
        return typeof value === 'number' && Number.isFinite(value);
      case 'string':
        return typeof value === 'string';
    }
  };
  const validateInputBindings = (
    targetId: string,
    bindings: readonly SceneInputBinding[],
    path: string,
  ) => {
    requireRecord('scenes', targetId, `${path}/scene`);
    const target = parseSceneData(project.scenes[targetId]?.data);
    if (!target) return;
    const supplied = new Set<string>();
    bindings.forEach((binding, index) => {
      if (supplied.has(binding.inputId))
        diagnostics.push(
          diagnostic(
            `${path}/inputs/${index}/inputId`,
            `Duplicate Scene input binding '${binding.inputId}'.`,
          ),
        );
      supplied.add(binding.inputId);
      const input = target.inputs.find((candidate) => candidate.id === binding.inputId);
      if (!input) {
        diagnostics.push(
          diagnostic(
            `${path}/inputs/${index}/inputId`,
            `Scene '${targetId}' does not declare input '${binding.inputId}'.`,
          ),
        );
      } else if (!sceneInputAccepts(input, binding.value)) {
        diagnostics.push(
          diagnostic(
            `${path}/inputs/${index}/value`,
            `Value does not match Scene input '${binding.inputId}' type '${input.type}'.`,
          ),
        );
      }
    });
    for (const input of target.inputs) {
      if (!input.nullable && input.defaultValue === undefined && !supplied.has(input.id))
        diagnostics.push(
          diagnostic(`${path}/inputs`, `Scene '${targetId}' requires input '${input.id}'.`),
        );
    }
  };
  const validateEngine2dMaterialApplication = (
    application: z.infer<typeof materialApplicationSchema> | null,
    path: string,
  ) => {
    if (!application) return;
    const materialId = application.material.$ref.id;
    requireRecord('materials', materialId, `${path}/material`);
    const resolved = resolveMaterialData(project, materialId).data;
    if (resolved && resolved.role !== 'engine-2d')
      diagnostics.push(
        diagnostic(`${path}/material`, 'Scene background Material must use the engine-2d role.'),
      );
    for (const [name, parameter] of Object.entries(application.parameters))
      if (parameter.source.kind === 'property')
        diagnostics.push(
          diagnostic(
            `${path}/parameters/${name}/source`,
            'Scene Material Applications cannot bind owner Properties because a Scene is not a Property owner.',
          ),
        );
    for (const [name, texture] of Object.entries(application.textures)) {
      const assetId = texture.source.$ref.id;
      const asset = project.assets[assetId];
      if (!asset)
        diagnostics.push(
          diagnostic(`${path}/textures/${name}/source/$ref`, `Missing texture asset '${assetId}'.`),
        );
      else if (parseAssetData(asset.data)?.kind !== 'image')
        diagnostics.push(
          diagnostic(
            `${path}/textures/${name}/source/$ref`,
            `Material texture override '${name}' must reference an image asset.`,
          ),
        );
    }
  };
  const validateMaterialParameter = (
    materialId: string,
    parameter: string,
    value: unknown,
    path: string,
    acceptedRoles: readonly string[],
  ) => {
    const resolved = resolveMaterialData(project, materialId);
    if (!resolved.data) {
      diagnostics.push(diagnostic(`${path}/material`, `Material '${materialId}' is invalid.`));
      return;
    }
    if (!acceptedRoles.includes(resolved.data.role))
      diagnostics.push(
        diagnostic(
          `${path}/material`,
          `Material role '${resolved.data.role}' is not valid for this presentation occurrence.`,
        ),
      );
    if (resolvedMaterialUsesCustomShader(resolved.data)) return;
    const uniform = resolved.data.preset.uniforms[parameter];
    if (!uniform) {
      diagnostics.push(
        diagnostic(
          `${path}/parameter`,
          `Material contract does not declare parameter '${parameter}'.`,
        ),
      );
      return;
    }
    if (uniform.binding != null)
      diagnostics.push(
        diagnostic(
          `${path}/parameter`,
          `Uniform '${parameter}' is renderer-bound to '${uniform.binding}' and cannot be occurrence-controlled.`,
        ),
      );
    if (isMaterialLutType(uniform.type))
      diagnostics.push(
        diagnostic(
          `${path}/parameter`,
          `A ${uniform.type} parameter cannot change during a Scene. Set it on the Material or its use.`,
        ),
      );
    else if (!isUniformValueCompatible(uniform.type, value))
      diagnostics.push(
        diagnostic(`${path}/value`, `Material Parameter value does not match ${uniform.type}.`),
      );
  };
  if (data.stage.kind === 'staged-room')
    requireRecord('rooms', data.stage.room.$ref.id, `${base}/stage/room`);
  if (data.stage.kind === 'blank') {
    if (data.stage.background.asset)
      requireRecord(
        'assets',
        data.stage.background.asset.$ref.id,
        `${base}/stage/background/asset`,
      );
    validateEngine2dMaterialApplication(
      data.stage.background.materialApplication,
      `${base}/stage/background/materialApplication`,
    );
    if (data.stage.layout)
      requireRecord('layouts', data.stage.layout.$ref.id, `${base}/stage/layout`);
  }
  const inputIds = new Set<string>();
  data.inputs.forEach((input, index) => {
    const path = `${base}/inputs/${index}`;
    if (inputIds.has(input.id))
      diagnostics.push(diagnostic(`${path}/id`, `Duplicate Scene input ID '${input.id}'.`));
    inputIds.add(input.id);
    if (input.defaultValue !== undefined && !sceneInputAccepts(input, input.defaultValue))
      diagnostics.push(
        diagnostic(
          `${path}/defaultValue`,
          `Default value does not match Scene input type '${input.type}'.`,
        ),
      );
  });
  const outcomeIds = new Set<string>();
  data.outcomes.forEach((outcome, index) => {
    if (outcomeIds.has(outcome.id))
      diagnostics.push(
        diagnostic(`${base}/outcomes/${index}/id`, `Duplicate Scene Outcome ID '${outcome.id}'.`),
      );
    outcomeIds.add(outcome.id);
  });
  const detachedSceneSafe = (targetSceneId: string, visiting = new Set<string>()): boolean => {
    const target = parseSceneData(project.scenes[targetSceneId]?.data);
    if (!target) return false;
    if (visiting.has(targetSceneId)) return true;
    visiting.add(targetSceneId);
    const unsafe = target.events.some((candidate) => {
      if (
        candidate.type === 'choice' ||
        candidate.type === 'call-dialogue' ||
        candidate.type === 'call-interaction' ||
        candidate.type === 'directed-room-change' ||
        candidate.type === 'navigation-attempt' ||
        (candidate.type === 'show-text' && candidate.wait === 'input') ||
        (candidate.type === 'wait' &&
          (candidate.waitKind === 'input' ||
            candidate.waitKind === 'operation' ||
            candidate.waitKind === 'audio' ||
            candidate.waitKind === 'layout-signal' ||
            candidate.waitKind === 'composition-signal')) ||
        (candidate.type === 'run-lua' && candidate.mayYield)
      )
        return true;
      if (
        (candidate.type === 'set-background' ||
          candidate.type === 'actor-cue' ||
          candidate.type === 'set-layout' ||
          candidate.type === 'material-parameter' ||
          candidate.type === 'transition-group' ||
          candidate.type === 'play-video' ||
          candidate.type === 'audio-cue') &&
        candidate.waitForCompletion
      )
        return true;
      if (candidate.type === 'stage-motion' && candidate.mode === 'once' && candidate.await)
        return true;
      if (candidate.type === 'stage-playback' && candidate.wait) return true;
      if (candidate.type === 'video-playback' && candidate.wait) return true;
      if (candidate.type === 'wait' && candidate.waitKind === 'playback') return true;
      if (candidate.type === 'call-scene' || candidate.type === 'start-detached-scene')
        return !detachedSceneSafe(candidate.scene.$ref.id, visiting);
      return false;
    });
    let terminalSafe = false;
    if (!unsafe) {
      if (target.terminal.kind === 'return') terminalSafe = true;
      else if (target.terminal.kind === 'continue-scene')
        terminalSafe = detachedSceneSafe(target.terminal.scene.$ref.id, visiting);
    }
    visiting.delete(targetSceneId);
    return !unsafe && terminalSafe;
  };
  data.events.forEach((step, index) => {
    const path = `${base}/events/${index}`;
    if (ids.has(step.id))
      diagnostics.push(diagnostic(`${path}/id`, `Duplicate Event ID '${step.id}'.`));
    ids.add(step.id);
    if (step.type !== 'comment') {
      const earlier = new Set(
        data.events
          .slice(0, index)
          .filter((candidate) => candidate.type !== 'comment' && candidate.enabled)
          .map((candidate) => candidate.id),
      );
      for (const [dependencyIndex, dependency] of step.completionDependencies.entries()) {
        if (!earlier.has(dependency))
          diagnostics.push(
            diagnostic(
              `${path}/completionDependencies/${dependencyIndex}`,
              `Completion dependency '${dependency}' must name an earlier Scene Event.`,
            ),
          );
      }
    }
    if ('condition' in step) validateCondition(step.condition, `${path}/condition`);
    if (step.type === 'wait') {
      if (step.waitKind === 'condition')
        validateCondition(step.waitCondition, `${path}/waitCondition`);
      if (step.waitKind === 'operation' || step.waitKind === 'audio') {
        const targetIndex = data.events.findIndex((candidate) => candidate.id === step.eventId);
        if (targetIndex < 0 || targetIndex >= index) {
          diagnostics.push(
            diagnostic(
              `${path}/eventId`,
              `${step.waitKind === 'operation' ? 'Presentation Operation' : 'Audio'} wait must name an earlier Scene Event.`,
            ),
          );
        } else {
          const target = data.events[targetIndex]!;
          if (
            step.waitKind === 'operation' &&
            !(
              target.type === 'set-background' ||
              target.type === 'actor-cue' ||
              target.type === 'set-layout' ||
              target.type === 'material-parameter' ||
              (target.type === 'stage-motion' && target.mode === 'once') ||
              target.type === 'play-video' ||
              target.type === 'transition-group'
            )
          )
            diagnostics.push(
              diagnostic(
                `${path}/eventId`,
                'Presentation Operation wait must name a presentation Event.',
              ),
            );
          if (step.waitKind === 'audio' && target.type !== 'audio-cue')
            diagnostics.push(
              diagnostic(`${path}/eventId`, 'Audio wait must name an Audio Cue Event.'),
            );
        }
      }
      if (step.waitKind === 'playback' && step.target.kind === 'video-event') {
        const videoEventId = step.target.eventId;
        const targetIndex = data.events.findIndex(
          (candidate) =>
            candidate.id === videoEventId && candidate.type !== 'comment' && candidate.enabled,
        );
        if (targetIndex < 0 || targetIndex >= index) {
          diagnostics.push(
            diagnostic(
              `${path}/target/eventId`,
              'Playback wait must name an earlier enabled Play Video Event.',
            ),
          );
        } else {
          const target = data.events[targetIndex]!;
          if (target.type !== 'play-video') {
            diagnostics.push(
              diagnostic(
                `${path}/target/eventId`,
                'Video-event playback wait must name a Play Video Event.',
              ),
            );
          } else {
            const loopPossiblyEnabled = data.events
              .slice(targetIndex + 1, index)
              .some(
                (mid) =>
                  mid.type !== 'comment' &&
                  mid.enabled &&
                  (mid.type === 'run-lua' ||
                    (mid.type === 'video-playback' &&
                      mid.eventId === videoEventId &&
                      mid.command.action === 'set-loop' &&
                      mid.command.loop)),
              );
            if (step.wait.kind === 'loop' && !loopPossiblyEnabled) {
              diagnostics.push(
                diagnostic(
                  `${path}/wait`,
                  'Wait for Loop is invalid on non-looping cinematic playback.',
                ),
              );
            }
            if (
              step.wait.kind === 'marker' &&
              step.wait.marker !== 'start' &&
              step.wait.marker !== 'end'
            ) {
              const markerName = step.wait.marker;
              const videoAsset = project.assets[target.video.$ref.id];
              const markers = videoAsset?.data.videoMarkers ?? [];
              if (videoAsset && !markers.some((m) => m.id === markerName)) {
                diagnostics.push(
                  diagnostic(
                    `${path}/wait/marker`,
                    `Playback marker '${markerName}' is not defined on Video Asset '${target.video.$ref.id}'.`,
                  ),
                );
              }
            }
          }
        }
      }
    }
    if (step.type === 'video-playback') {
      const targetIndex = data.events.findIndex(
        (candidate) =>
          candidate.id === step.eventId && candidate.type !== 'comment' && candidate.enabled,
      );
      if (targetIndex < 0 || targetIndex >= index) {
        diagnostics.push(
          diagnostic(
            `${path}/eventId`,
            'Video playback control must name an earlier enabled Play Video Event.',
          ),
        );
      } else {
        const target = data.events[targetIndex]!;
        if (target.type !== 'play-video') {
          diagnostics.push(
            diagnostic(`${path}/eventId`, 'Video playback control must name a Play Video Event.'),
          );
        } else {
          const videoAsset = project.assets[target.video.$ref.id];
          const markers = videoAsset?.data.videoMarkers ?? [];
          if (
            step.command.action === 'seek-marker' &&
            step.command.marker !== 'start' &&
            step.command.marker !== 'end'
          ) {
            const markerName = step.command.marker;
            if (videoAsset && !markers.some((m) => m.id === markerName)) {
              diagnostics.push(
                diagnostic(
                  `${path}/command/marker`,
                  `Playback marker '${markerName}' is not defined on Video Asset '${target.video.$ref.id}'.`,
                ),
              );
            }
          }
          if (
            step.wait?.kind === 'marker' &&
            step.wait.marker !== 'start' &&
            step.wait.marker !== 'end'
          ) {
            const waitMarker = step.wait.marker;
            if (videoAsset && !markers.some((m) => m.id === waitMarker)) {
              diagnostics.push(
                diagnostic(
                  `${path}/wait/marker`,
                  `Playback marker '${waitMarker}' is not defined on Video Asset '${target.video.$ref.id}'.`,
                ),
              );
            }
          }
        }
      }
      if (step.wait) {
        const { command, wait } = step;
        if (
          command.action === 'stop' ||
          command.action === 'pause' ||
          command.action === 'cancel-waits'
        ) {
          diagnostics.push(
            diagnostic(
              `${path}/wait`,
              'Video playback wait cannot be combined with stop, pause, or cancel-waits.',
            ),
          );
        } else if (command.action === 'set-loop') {
          if (command.loop && wait.kind === 'completion') {
            diagnostics.push(
              diagnostic(`${path}/wait`, 'Wait for Completion is invalid when enabling loop.'),
            );
          } else if (!command.loop && wait.kind === 'loop') {
            diagnostics.push(
              diagnostic(`${path}/wait`, 'Wait for Loop is invalid when disabling loop.'),
            );
          }
        } else if (
          command.action === 'set-range' &&
          wait.kind === 'position' &&
          wait.timeMs > command.endMs - command.startMs
        ) {
          diagnostics.push(
            diagnostic(
              `${path}/wait/timeMs`,
              'Wait for Position exceeds the selected clip range duration.',
            ),
          );
        }
      }
    }
    if (step.type === 'stage-playback' && step.wait) {
      const { command, wait } = step;
      if (
        command.action === 'stop' ||
        command.action === 'pause' ||
        command.action === 'cancel-waits'
      ) {
        diagnostics.push(
          diagnostic(
            `${path}/wait`,
            'Stage playback wait cannot be combined with stop, pause, or cancel-waits.',
          ),
        );
      } else if (command.action === 'set-loop') {
        if (command.loop && wait.kind === 'completion') {
          diagnostics.push(
            diagnostic(`${path}/wait`, 'Wait for Completion is invalid when enabling loop.'),
          );
        } else if (!command.loop && wait.kind === 'loop') {
          diagnostics.push(
            diagnostic(`${path}/wait`, 'Wait for Loop is invalid when disabling loop.'),
          );
        }
      } else if (
        command.action === 'set-range' &&
        wait.kind === 'position' &&
        wait.timeMs > command.endMs - command.startMs
      ) {
        diagnostics.push(
          diagnostic(
            `${path}/wait/timeMs`,
            'Wait for Position exceeds the selected clip range duration.',
          ),
        );
      }
    }
    if (step.type === 'set-background') {
      if (step.asset) requireRecord('assets', step.asset.$ref.id, `${path}/asset`);
      validateEngine2dMaterialApplication(step.materialApplication, `${path}/materialApplication`);
      if (step.transition === 'fade') {
        if (step.durationMs <= 0)
          diagnostics.push(
            diagnostic(
              `${path}/durationMs`,
              'Animated background transitions require a positive duration.',
            ),
          );
      } else {
        if (step.durationMs !== 0)
          diagnostics.push(
            diagnostic(
              `${path}/durationMs`,
              'Immediate background transitions require zero duration.',
            ),
          );
        if (step.waitForCompletion)
          diagnostics.push(
            diagnostic(
              `${path}/waitForCompletion`,
              'Immediate background transitions cannot wait for completion.',
            ),
          );
      }
    }
    if (step.type === 'actor-cue') {
      requireRecord('characters', step.character.$ref.id, `${path}/character`);
      if (step.transition === 'none') {
        if (step.durationMs !== 0)
          diagnostics.push(
            diagnostic(`${path}/durationMs`, 'Immediate actor changes require zero duration.'),
          );
        if (step.waitForCompletion)
          diagnostics.push(
            diagnostic(
              `${path}/waitForCompletion`,
              'Immediate actor changes cannot wait for completion.',
            ),
          );
      } else if (step.durationMs <= 0)
        diagnostics.push(
          diagnostic(
            `${path}/durationMs`,
            'Animated actor transitions require a positive duration.',
          ),
        );
      if (
        step.transition === 'slide' &&
        step.action !== 'show' &&
        step.action !== 'hide' &&
        step.action !== 'move'
      )
        diagnostics.push(
          diagnostic(
            `${path}/transition`,
            'Slide is valid only for show, hide, and move actor actions.',
          ),
        );
    }
    if (step.type === 'call-scene' || step.type === 'start-detached-scene')
      validateInputBindings(step.scene.$ref.id, step.inputs, path);
    if (step.type === 'start-detached-scene') {
      if (!detachedSceneSafe(step.scene.$ref.id))
        diagnostics.push(
          diagnostic(
            `${path}/scene`,
            `Detached Scene '${step.scene.$ref.id}' contains foreground-only or exclusive player-input work.`,
          ),
        );
      if (
        step.owner === 'active-room' &&
        project.entrypoint?.kind === 'scene' &&
        sceneId === project.entrypoint.id
      )
        diagnostics.push(
          diagnostic(
            `${path}/owner`,
            'Active Room detached ownership is unavailable before a Current Room exists.',
          ),
        );
    }
    if (step.type === 'call-dialogue')
      requireRecord('dialogues', step.dialogue.$ref.id, `${path}/dialogue`);
    if (step.type === 'show-text' && step.speaker)
      requireRecord('characters', step.speaker.$ref.id, `${path}/speaker`);
    if (
      step.type === 'audio-filter' &&
      step.target.kind === 'instance' &&
      step.target.instanceOwner === 'room'
    )
      requireRecord('rooms', step.target.instanceRoom.$ref.id, `${path}/target/instanceRoom`);
    if (step.type === 'audio-cue') {
      if (step.duck !== undefined && step.purpose !== 'voice')
        diagnostics.push(diagnostic(`${path}/duck`, 'Ducking is only supported on Voice cues.'));
      if (step.asset) requireRecord('assets', step.asset.$ref.id, `${path}/asset`);
      if (step.speaker) requireRecord('characters', step.speaker.$ref.id, `${path}/speaker`);
      const playing = step.action === 'play' || step.action === 'fade-in';
      if ((step.speaker || step.speechSync === false) && (!playing || step.purpose !== 'voice'))
        diagnostics.push(diagnostic(path, 'Speech options require Voice playback.'));
      if (playing && !step.asset)
        diagnostics.push(diagnostic(`${path}/asset`, 'Audio playback requires an Audio Asset.'));
      if (!playing && step.asset)
        diagnostics.push(
          diagnostic(`${path}/asset`, 'Audio stop and fade-out actions cannot name an Asset.'),
        );
      if (step.lifetime === 'desired-loop') {
        if (!step.instanceId)
          diagnostics.push(
            diagnostic(
              `${path}/instanceId`,
              'Desired looping audio requires a stable instance ID.',
            ),
          );
        if (step.purpose !== 'music' && step.purpose !== 'ambience')
          diagnostics.push(
            diagnostic(
              `${path}/purpose`,
              'Desired looping audio is supported only for Music and Ambience.',
            ),
          );
        if (step.waitForCompletion)
          diagnostics.push(
            diagnostic(
              `${path}/waitForCompletion`,
              'Desired looping audio cannot wait for decoder completion.',
            ),
          );
        if (step.causality !== 'causal')
          diagnostics.push(
            diagnostic(
              `${path}/causality`,
              'Desired looping audio is reconstructible state, not disposable work.',
            ),
          );
        if (step.synchronized)
          diagnostics.push(
            diagnostic(
              `${path}/synchronized`,
              'Desired looping audio cannot be a synchronized one-shot cue.',
            ),
          );
        if (step.skipBehavior !== 'stop')
          diagnostics.push(
            diagnostic(
              `${path}/skipBehavior`,
              'Desired looping audio uses durable target state rather than one-shot skip behavior.',
            ),
          );
      } else {
        if (step.action === 'stop' || step.action === 'fade-out')
          diagnostics.push(
            diagnostic(
              `${path}/action`,
              'One-shot Scene audio starts a new playback; stop/fade-out require desired-loop targeting.',
            ),
          );
        if (step.replacementGroup !== null)
          diagnostics.push(
            diagnostic(
              `${path}/replacementGroup`,
              'One-shot audio cannot declare a replacement group.',
            ),
          );
        if ((step.waitForCompletion || step.synchronized) && step.causality !== 'causal')
          diagnostics.push(
            diagnostic(`${path}/causality`, 'Awaited or synchronized one-shots must be causal.'),
          );
        if (step.purpose === 'ui-sound') {
          if (step.causality !== 'disposable' || step.waitForCompletion || step.synchronized)
            diagnostics.push(
              diagnostic(
                `${path}/purpose`,
                'UI Sound is disposable and cannot await, synchronize with, or control gameplay.',
              ),
            );
          if (step.pausePolicy !== 'unscaled')
            diagnostics.push(
              diagnostic(
                `${path}/pausePolicy`,
                'UI Sound must continue on unscaled presentation time.',
              ),
            );
        }
      }
      if (step.spatialBinding)
        for (const issue of audioSpatialTargetIssues(project, step.spatialBinding, {
          sceneActorSlots: data.events.flatMap((candidate) =>
            candidate.type === 'actor-cue' ? [candidate.slotId] : [],
          ),
        }))
          diagnostics.push(diagnostic(`${path}/spatialBinding/${issue.path}`, issue.message));
    }
    if (step.type === 'set-variable')
      validateVariableValue(step.variable.$ref.id, step.value, `${path}/value`);
    if (step.type === 'gameplay-effect-batch')
      validateSceneGameplayCommands(step.operations, `${path}/operations`, 'batch');
    if (step.type === 'runtime-world-transaction') {
      step.operations.forEach((operation, operationIndex) => {
        const operationPath = `${path}/operations/${operationIndex}`;
        const requireInstance = (
          instance:
            | { kind: 'room'; room: { $ref: { id: string } } }
            | { kind: 'character'; character: { $ref: { id: string } } }
            | { kind: 'interactable'; interactable: { $ref: { id: string } } },
          instancePath: string,
        ) => {
          if (instance.kind === 'room')
            requireRecord('rooms', instance.room.$ref.id, `${instancePath}/room`);
          else if (instance.kind === 'character')
            requireRecord('characters', instance.character.$ref.id, `${instancePath}/character`);
          else
            requireRecord(
              'interactables',
              instance.interactable.$ref.id,
              `${instancePath}/interactable`,
            );
        };
        const requireSource = (
          source:
            | { kind: 'archetype'; archetype: { $ref: { id: string } } }
            | {
                kind: 'compiled-instance' | 'effective-instance';
                instance:
                  | { kind: 'room'; room: { $ref: { id: string } } }
                  | { kind: 'character'; character: { $ref: { id: string } } }
                  | { kind: 'interactable'; interactable: { $ref: { id: string } } };
              },
          sourcePath: string,
        ) => {
          if (source.kind === 'archetype')
            requireRecord('archetypes', source.archetype.$ref.id, `${sourcePath}/archetype`);
          else requireInstance(source.instance, `${sourcePath}/instance`);
        };
        if ('source' in operation) requireSource(operation.source, `${operationPath}/source`);
        if (operation.kind === 'create-interactable')
          requireRecord(
            'interactables',
            operation.definition.$ref.id,
            `${operationPath}/definition`,
          );
        if ('instance' in operation)
          requireInstance(operation.instance, `${operationPath}/instance`);
        if (operation.kind === 'retarget-room-exit') {
          requireRecord('rooms', operation.room.$ref.id, `${operationPath}/room`);
          requireRecord('rooms', operation.target.$ref.id, `${operationPath}/target`);
        }
      });
    }
    if (step.type === 'directed-room-change' || step.type === 'navigation-attempt')
      requireRecord('rooms', step.room.$ref.id, `${path}/room`);
    if (step.type === 'call-interaction') {
      requireRecord('verbs', step.verb.$ref.id, `${path}/verb`);
      step.bindings.forEach((binding, bindingIndex) => {
        const subjectPath = `${path}/bindings/${bindingIndex}/subject`;
        const subject = binding.subject;
        if (subject.kind === 'character')
          requireRecord('characters', subject.character.$ref.id, `${subjectPath}/character`);
        else if (subject.kind === 'interactable') {
          const instanceId = subject.interactable.$ref.id;
          if (!project.interactableInstances[instanceId])
            diagnostics.push(
              diagnostic(
                `${subjectPath}/interactable`,
                `Missing Interactable Instance '${instanceId}'.`,
              ),
            );
        } else if (subject.feature.ownerKind === 'room')
          requireRecord('rooms', subject.feature.room.$ref.id, `${subjectPath}/feature/room`);
        else {
          const instanceId = subject.feature.interactable.$ref.id;
          if (!project.interactableInstances[instanceId])
            diagnostics.push(
              diagnostic(
                `${subjectPath}/feature/interactable`,
                `Missing Interactable Instance '${instanceId}'.`,
              ),
            );
        }
      });
    }
    if (step.type === 'set-layout') {
      if (step.layout) requireRecord('layouts', step.layout.$ref.id, `${path}/layout`);
      if (step.action === 'hide' && step.layout !== null)
        diagnostics.push(diagnostic(`${path}/layout`, 'Hide Layout actions cannot name a Layout.'));
      if (step.action !== 'hide' && step.layout === null)
        diagnostics.push(
          diagnostic(`${path}/layout`, 'Show and swap Layout actions require a Layout.'),
        );
      if (step.transition === 'fade') {
        if (step.durationMs <= 0)
          diagnostics.push(
            diagnostic(
              `${path}/durationMs`,
              'Animated Layout transitions require a positive duration.',
            ),
          );
      } else {
        if (step.durationMs !== 0)
          diagnostics.push(
            diagnostic(`${path}/durationMs`, 'Immediate Layout changes require zero duration.'),
          );
        if (step.waitForCompletion)
          diagnostics.push(
            diagnostic(
              `${path}/waitForCompletion`,
              'Immediate Layout changes cannot wait for completion.',
            ),
          );
      }
    }
    if (step.type === 'material-parameter') {
      requireRecord('materials', step.material.$ref.id, `${path}/material`);
      const acceptedRoles =
        step.target.kind === 'layout'
          ? ['rmlui-decorator']
          : step.target.kind === 'postprocess'
            ? ['postprocess']
            : ['engine-2d'];
      validateMaterialParameter(
        step.material.$ref.id,
        step.parameter,
        step.value,
        path,
        acceptedRoles,
      );
      if (step.target.kind === 'actor') {
        const target = step.target;
        const slotExists = data.events.some(
          (candidate) => candidate.type === 'actor-cue' && candidate.slotId === target.slotId,
        );
        if (!slotExists)
          diagnostics.push(
            diagnostic(
              `${path}/target/slotId`,
              `Scene Actor slot '${target.slotId}' does not exist.`,
            ),
          );
      } else if (step.target.kind === 'postprocess') {
        const target = step.target;
        const effectExists = data.events.some(
          (candidate) =>
            candidate.type === 'postprocess-effect' &&
            candidate.action === 'upsert' &&
            candidate.instanceId === target.instanceId,
        );
        if (!effectExists)
          diagnostics.push(
            diagnostic(
              `${path}/target/instanceId`,
              `Postprocess Effect '${target.instanceId}' is never authored in this Scene.`,
            ),
          );
      }
      if (step.transition === 'tween') {
        if (step.durationMs <= 0)
          diagnostics.push(
            diagnostic(
              `${path}/durationMs`,
              'Material Parameter transitions require a positive duration.',
            ),
          );
        if (typeof step.value === 'boolean' || Number.isInteger(step.value)) {
          const resolved = resolveMaterialData(project, step.material.$ref.id);
          const uniform =
            resolved.data && !resolvedMaterialUsesCustomShader(resolved.data)
              ? resolved.data.preset.uniforms[step.parameter]
              : undefined;
          if (uniform?.type === 'bool' || uniform?.type === 'int')
            diagnostics.push(
              diagnostic(
                `${path}/transition`,
                'Boolean and integer Material Parameters cannot use finite interpolation.',
              ),
            );
        }
      } else {
        if (step.durationMs !== 0)
          diagnostics.push(
            diagnostic(
              `${path}/durationMs`,
              'Immediate Material Parameter assignments require zero duration.',
            ),
          );
        if (step.waitForCompletion)
          diagnostics.push(
            diagnostic(
              `${path}/waitForCompletion`,
              'Immediate Material Parameter assignments cannot wait for completion.',
            ),
          );
      }
    }
    if (step.type === 'play-video') {
      const videoId = step.video.$ref.id;
      const asset = project.assets[videoId];
      if (!asset)
        diagnostics.push(diagnostic(`${path}/video/$ref`, `Missing video asset '${videoId}'.`));
      else if (parseAssetData(asset.data)?.kind !== 'video')
        diagnostics.push(diagnostic(`${path}/video`, 'Play Video requires a Video Asset.'));
      if (step.audioSource === 'external') {
        if (!step.audioAsset) {
          diagnostics.push(
            diagnostic(`${path}/audioAsset`, 'External cinematic audio requires an Audio Asset.'),
          );
        } else {
          const audioId = step.audioAsset.$ref.id;
          const audio = project.assets[audioId];
          if (!audio)
            diagnostics.push(
              diagnostic(`${path}/audioAsset/$ref`, `Missing audio asset '${audioId}'.`),
            );
          else if (parseAssetData(audio.data)?.kind !== 'audio')
            diagnostics.push(
              diagnostic(`${path}/audioAsset`, 'External cinematic audio requires an Audio Asset.'),
            );
        }
      } else if (step.audioAsset != null) {
        diagnostics.push(
          diagnostic(
            `${path}/audioAsset`,
            'Embedded cinematic audio cannot configure an external Audio Asset.',
          ),
        );
      }
    }
    if (step.type === 'stage-motion') {
      if (step.mode === 'ambient') {
        if (step.action === 'set' && !step.entry)
          diagnostics.push(
            diagnostic(
              `${path}/entry`,
              'Ambient stage-motion set requires an Ambient Motion Entry ID.',
            ),
          );
        if (step.action === 'set' && !step.track)
          diagnostics.push(
            diagnostic(`${path}/track`, 'Ambient stage-motion set requires a Motion Track.'),
          );
        if (step.action !== 'set' && step.track !== null)
          diagnostics.push(
            diagnostic(
              `${path}/track`,
              'Ambient stage-motion disable/clear cannot configure a Motion Track.',
            ),
          );
        if (step.track?.kind === 'record')
          requireRecord('motion-tracks', step.track.track.$ref.id, `${path}/track/track`);
      } else if (step.track.kind === 'record') {
        requireRecord('motion-tracks', step.track.track.$ref.id, `${path}/track/track`);
      }
    }
    if (step.type === 'postprocess-effect') {
      if (step.action === 'remove') {
        if (step.materialApplication !== null)
          diagnostics.push(
            diagnostic(
              `${path}/materialApplication`,
              'Removing a Postprocess Effect cannot configure a Material Application.',
            ),
          );
      } else if (!step.materialApplication) {
        diagnostics.push(
          diagnostic(
            `${path}/materialApplication`,
            'Adding a Postprocess Effect requires a Material Application.',
          ),
        );
      } else {
        const materialId = step.materialApplication.material.$ref.id;
        requireRecord('materials', materialId, `${path}/materialApplication/material`);
        const resolved = resolveMaterialData(project, materialId);
        if (resolved.data?.role !== 'postprocess')
          diagnostics.push(
            diagnostic(
              `${path}/materialApplication/material`,
              'Postprocess Effects require postprocess Materials.',
            ),
          );
        for (const [name, texture] of Object.entries(step.materialApplication.textures)) {
          const asset = project.assets[texture.source.$ref.id];
          if (!asset)
            diagnostics.push(
              diagnostic(
                `${path}/materialApplication/textures/${name}/source/$ref`,
                `Missing texture asset '${texture.source.$ref.id}'.`,
              ),
            );
          else if (parseAssetData(asset.data)?.kind !== 'image')
            diagnostics.push(
              diagnostic(
                `${path}/materialApplication/textures/${name}/source/$ref`,
                `Material texture override '${name}' must reference an image asset.`,
              ),
            );
        }
      }
    }
    if (step.type === 'transition-group') {
      if (step.transitionKind === 'cut') {
        if (step.durationMs !== 0)
          diagnostics.push(
            diagnostic(`${path}/durationMs`, 'Cut transition groups require zero duration.'),
          );
        if (step.waitForCompletion)
          diagnostics.push(
            diagnostic(
              `${path}/waitForCompletion`,
              'Cut transition groups cannot wait for completion.',
            ),
          );
        if (step.color !== null)
          diagnostics.push(
            diagnostic(`${path}/color`, 'Cut transition groups do not accept a color.'),
          );
      } else {
        if (step.durationMs <= 0)
          diagnostics.push(
            diagnostic(
              `${path}/durationMs`,
              'Animated transition groups require a positive duration.',
            ),
          );
        if (step.transitionKind === 'dissolve' && step.color !== null)
          diagnostics.push(
            diagnostic(`${path}/color`, 'Dissolve transition groups do not accept a color.'),
          );
      }
      const childIds = new Set<string>();
      step.children.forEach((child, childIndex) => {
        const childPath = `${path}/children/${childIndex}`;
        if (childIds.has(child.id))
          diagnostics.push(
            diagnostic(`${childPath}/id`, `Duplicate transition-group child ID '${child.id}'.`),
          );
        childIds.add(child.id);
        if (child.type === 'set-background') {
          if (child.asset) requireRecord('assets', child.asset.$ref.id, `${childPath}/asset`);
          validateEngine2dMaterialApplication(
            child.materialApplication,
            `${childPath}/materialApplication`,
          );
        }
        if (child.type === 'actor-cue')
          requireRecord('characters', child.character.$ref.id, `${childPath}/character`);
        if (child.type === 'set-layout') {
          if (child.action === 'hide' && child.layout !== null)
            diagnostics.push(
              diagnostic(
                `${childPath}/layout`,
                'Hide transition-group Layout mutations cannot name a Layout.',
              ),
            );
          if (child.action !== 'hide' && child.layout === null)
            diagnostics.push(
              diagnostic(
                `${childPath}/layout`,
                'Show and swap transition-group Layout mutations require a Layout.',
              ),
            );
          if (child.slot !== 'overlay' && child.slot !== 'custom')
            diagnostics.push(
              diagnostic(
                `${childPath}/slot`,
                'Transition-group Layout mutations may target only WorldOverlay slots.',
              ),
            );
          if (child.layout) {
            requireRecord('layouts', child.layout.$ref.id, `${childPath}/layout`);
            const layoutData = project.layouts[child.layout.$ref.id]?.data;
            const target =
              layoutData && typeof layoutData === 'object' && 'target' in layoutData
                ? layoutData.target
                : null;
            if (
              target !== 'scene-overlay' &&
              target !== 'room-overlay' &&
              target !== 'custom-overlay'
            )
              diagnostics.push(
                diagnostic(
                  `${childPath}/layout`,
                  'Transition-group Layout mutations require a Layout whose resolved authored target participates in WorldOverlay.',
                ),
              );
          }
        }
      });
    }
    if (step.type === 'conditional-branch') {
      const armIds = new Set<string>();
      for (const [armIndex, arm] of step.branches.entries()) {
        if (armIds.has(arm.id))
          diagnostics.push(
            diagnostic(`${path}/branches/${armIndex}/id`, `Duplicate branch ID '${arm.id}'.`),
          );
        armIds.add(arm.id);
        validateCondition(arm.condition, `${path}/branches/${armIndex}/condition`);
        if (!data.events.some((candidate) => candidate.id === arm.targetStepId))
          diagnostics.push(
            diagnostic(
              `${path}/branches/${armIndex}/targetStepId`,
              `Missing target step '${arm.targetStepId}'.`,
            ),
          );
      }
      if (!data.events.some((candidate) => candidate.id === step.fallbackStepId))
        diagnostics.push(
          diagnostic(`${path}/fallbackStepId`, `Missing fallback step '${step.fallbackStepId}'.`),
        );
    }
    if (step.type === 'choice') {
      const optionIds = new Set<string>();
      for (const [optionIndex, option] of step.options.entries()) {
        if (optionIds.has(option.id))
          diagnostics.push(
            diagnostic(`${path}/options/${optionIndex}/id`, `Duplicate option ID '${option.id}'.`),
          );
        optionIds.add(option.id);
        validateCondition(option.condition, `${path}/options/${optionIndex}/condition`);
        validateSceneGameplayCommands(
          option.effects,
          `${path}/options/${optionIndex}/effects`,
          'choice',
        );
        if (!data.events.some((candidate) => candidate.id === option.targetStepId))
          diagnostics.push(
            diagnostic(
              `${path}/options/${optionIndex}/targetStepId`,
              `Missing target step '${option.targetStepId}'.`,
            ),
          );
      }
    }
  });
  const terminal = data.terminal;
  if (terminal.kind === 'return') {
    if (terminal.outcome !== null && !outcomeIds.has(terminal.outcome))
      diagnostics.push(
        diagnostic(
          `${base}/terminal/outcome`,
          `Return Outcome '${terminal.outcome}' is not declared by this Scene.`,
        ),
      );
    if (project.entrypoint?.kind === 'scene' && project.entrypoint.id === sceneId)
      diagnostics.push(
        diagnostic(
          `${base}/terminal`,
          'A project-entrypoint Scene cannot Return without a caller.',
        ),
      );
  }
  if (project.entrypoint?.kind === 'scene' && project.entrypoint.id === sceneId) {
    for (let index = 0; index < data.inputs.length; index += 1) {
      const input = data.inputs[index]!;
      if (!input.nullable && input.defaultValue === undefined)
        diagnostics.push(
          diagnostic(
            `${base}/inputs/${index}`,
            `Project-entrypoint Scene input '${input.id}' requires a default value or nullable type.`,
          ),
        );
    }
  }
  if (terminal.kind === 'continue-scene')
    validateInputBindings(terminal.scene.$ref.id, terminal.inputs, `${base}/terminal`);
  if (terminal.kind === 'continue-dialogue')
    requireRecord('dialogues', terminal.dialogue.$ref.id, `${base}/terminal/dialogue`);
  if (
    terminal.kind === 'release-to-exploration' &&
    project.entrypoint?.kind === 'scene' &&
    project.entrypoint.id === sceneId
  )
    diagnostics.push(
      diagnostic(
        `${base}/terminal`,
        'A project-entrypoint Scene cannot release to Exploration before a Current Room exists.',
      ),
    );

  const unconditionalTargets = (candidateId: string): string[] => {
    const candidate = parseSceneData(project.scenes[candidateId]?.data);
    if (!candidate) return [];
    const hasDynamicControl = candidate.events.some(
      (step) => step.type === 'conditional-branch' || step.type === 'choice',
    );
    const called = hasDynamicControl
      ? []
      : candidate.events.flatMap((step) =>
          step.type === 'call-scene' && step.enabled && step.condition === undefined
            ? [step.scene.$ref.id]
            : [],
        );
    if (candidate.terminal.kind === 'continue-scene') called.push(candidate.terminal.scene.$ref.id);
    return called;
  };
  const visiting = new Set<string>();
  const visited = new Set<string>();
  const findCycle = (candidateId: string): boolean => {
    if (visiting.has(candidateId)) return true;
    if (visited.has(candidateId)) return false;
    visiting.add(candidateId);
    for (const targetId of unconditionalTargets(candidateId)) if (findCycle(targetId)) return true;
    visiting.delete(candidateId);
    visited.add(candidateId);
    return false;
  };
  if (findCycle(sceneId))
    diagnostics.push(
      diagnostic(
        `${base}/terminal`,
        'Scene participates in a statically unconditional Scene call/continue cycle.',
      ),
    );
  return diagnostics;
}
