import {
  playbackWaitSchema,
  stagePlaybackCommandSchema,
  videoPlaybackCommandSchema,
} from './stage-playback';
import { z } from 'zod';
import { projectInputActionsSchema } from './input-actions';
import { nativeOperation } from './native-schema-operations';
import { compiledMotionTrackSchema } from './authoring-motion-tracks';
import {
  compositionBindingsSchema,
  compiledCompositionSchemas,
  compositionSignalsSchema,
  compositionSurfacesSchema,
} from './authoring-composition-contract';
import { entityIdSchema, expressionWeightSchema, layoutContractIdSchema } from './authoring-common';
import { materialCurveValueSchema, materialGradientValueSchema } from './authoring-shaders';
import {
  layered2dBlinkSchema,
  model3dProfileSchema,
  model3dPoseSchema,
  model3dBlinkSchema,
  model3dSpeakingSchema,
  model3dExpressionOverrideSchema,
  model3dAppearanceOverrideSchema,
  characterIdleDataSchema,
} from './authoring-characters';
import { audioLoopRangeSchema, imageSamplingValues } from './authoring-assets';
import { dropSelectionSchema } from './authoring-flow';
import {
  authoringTypographySchema,
  fontFamilySchema,
  speechBlipConfigSchema,
  textStyleSchema,
} from './authoring-typography';
import {
  videoPlacementFields,
  motionPlaybackPolicySchema,
  animationMarkerSchema,
} from './authoring-animations';
import {
  audioFilterMutationSchemaFor,
  compiledAudioFilterTargetSchema,
  audioLoopOverrideSchema,
  audioSpatialBindingSchemaFor,
  validateAudioCueBinding,
  validateAudioSpatialBinding,
  audioStartMsSchema,
  stageVideoAudioSchema,
  validateAudioCueTiming,
} from './authoring-audio';
import { MAX_REFERENCE_RESOLUTION_DIMENSION } from './project-display-contract';
import {
  spatialCameraSchema,
  dropSurfaceSchemaFor,
  roomDropSurfaceClaimSchema,
  reactiveDriverSchema,
  stageControllerSchemaFor,
  validateControllerSchema,
  validateActivityScope,
  spatialGridMeshSchema,
  MAX_STAGE_OUTPUT_POSTPROCESS_PASSES,
  stageOutputPassClockValues,
  spatialOutputSchema,
  MAX_STAGE_SURFACE_AXIS,
  layoutSurfaceSizeError,
  stageSurfaceSourceSchema,
  modelSocketSchema,
  spatialTransformSchema,
  compositingSchemaFor,
  deformationSchemaFor,
  particleEmitterSchemaFor,
  simulationSurfaceSchemaFor,
  stageAudioSourceSchemaFor,
  spatialLightSchema,
  spatialLightPatchSchema,
  stageParameterPatchSchema,
  stageImpulseSchema,
  spatialToneMappingSchema,
  validateModelPlaybackCommand,
} from './authoring-spatial';
import { collidersSchema } from './stage-colliders';
import { simulationTextureOverrideShape } from './authoring-material-applications';

/**
 * The sole gameplay JSON contract for the native decoder. This is
 * deliberately independent of the editable AuthoringProject shape.
 */
export const COMPILED_PROJECT_SCHEMA = 'noveltea.compiled.project' as const;
export const COMPILED_PROJECT_FORMAT_VERSION = 1 as const;
export const COMPILED_PROJECT_SAVE_CONTRACT_PATTERN = /^sc2:[0-9a-f]{32}$/u;

const strict = <Shape extends z.ZodRawShape>(shape: Shape) => z.object(shape).strict();
const id = entityIdSchema;
const spatialStageId = z.union([
  id,
  z
    .string()
    .regex(/^(?:room|archetype):[a-z][a-z0-9]*(?:-[a-z0-9]+)*:[a-z][a-z0-9]*(?:-[a-z0-9]+)*$/u),
]);
const finiteNumber = z.number().finite();
const positiveFiniteNumber = finiteNumber.positive();
const runtimeMessageRefSchema = strict({
  kind: z.literal('message'),
  id: z.number().int().nonnegative(),
});
const runtimeValueSchema = z.union([
  z.null(),
  z.boolean(),
  finiteNumber,
  z.string(),
  runtimeMessageRefSchema,
]);

const typedReference = <Collection extends string>(collection: Collection) =>
  strict({
    id,
    kind: z.literal(collection),
  });

const assetReferenceSchema = typedReference('asset');
const animationReferenceSchema = typedReference('animation');
const archetypeReferenceSchema = typedReference('archetype');
const characterReferenceSchema = typedReference('character');
const dialogueReferenceSchema = typedReference('dialogue');
const interactableDefinitionReferenceSchema = typedReference('interactable-definition');
const interactableReferenceSchema = typedReference('interactable');
const interactionReferenceSchema = typedReference('interaction');
const layoutReferenceSchema = typedReference('layout');
const materialReferenceSchema = typedReference('material');
const compiledRasterVisualSchema = z.discriminatedUnion('kind', [
  strict({ kind: z.literal('image'), image: assetReferenceSchema }),
  strict({
    kind: z.literal('animation'),
    animation: animationReferenceSchema,
    motionId: id.nullable(),
    playback: motionPlaybackPolicySchema.nullable(),
  }),
]);
export const compiledVideoTransparencySchema = z.discriminatedUnion('mode', [
  strict({ mode: z.literal('auto') }),
  strict({ mode: z.literal('opaque') }),
  strict({ mode: z.literal('external-mask'), mask: assetReferenceSchema }),
]);
const { transparency: _authoredVideoTransparency, ...compiledVideoPlacementFields } =
  videoPlacementFields;
export const compiledVisualSchema = z.discriminatedUnion('kind', [
  ...compiledRasterVisualSchema.options,
  strict({
    kind: z.literal('video'),
    video: assetReferenceSchema,
    ...compiledVideoPlacementFields,
    transparency: compiledVideoTransparencySchema.optional(),
    audio: stageVideoAudioSchema.optional(),
  }).refine((v) => v.endMs === null || v.endMs > v.startMs),
]);
const compiledMaterialRoleSchema = z.enum([
  'engine-2d',
  'active-text',
  'rmlui-decorator',
  'rmlui-filter',
  'postprocess',
  'hotspot-overlay',
  'transition',
  'engine-3d',
  'simulation',
  'particle-process',
  'particle-draw',
]);
const compiledMaterialParameterTypeSchema = z.enum([
  'float',
  'vec2',
  'vec3',
  'vec4',
  'color',
  'int',
  'bool',
  'curve',
  'gradient',
]);
const compiledMaterialParameterValueSchema = z.discriminatedUnion('type', [
  strict({ type: z.literal('float'), value: z.number().finite() }),
  strict({
    type: z.literal('vec2'),
    value: z.tuple([z.number().finite(), z.number().finite()]),
  }),
  strict({
    type: z.literal('vec3'),
    value: z.tuple([z.number().finite(), z.number().finite(), z.number().finite()]),
  }),
  strict({
    type: z.literal('vec4'),
    value: z.tuple([
      z.number().finite(),
      z.number().finite(),
      z.number().finite(),
      z.number().finite(),
    ]),
  }),
  strict({
    type: z.literal('color'),
    value: strict({
      r: z.number().finite(),
      g: z.number().finite(),
      b: z.number().finite(),
      a: z.number().finite(),
    }),
  }),
  strict({
    type: z.literal('int'),
    value: z.number().int().min(-16_777_216).max(16_777_216),
  }),
  strict({ type: z.literal('bool'), value: z.boolean() }),
  strict({ type: z.literal('curve'), value: materialCurveValueSchema }),
  strict({ type: z.literal('gradient'), value: materialGradientValueSchema }),
]);
const compiledMaterialParameterSchema = strict({
  name: z.string().min(1),
  type: compiledMaterialParameterTypeSchema,
  rendererBinding: z.string().min(1).nullable(),
});
const compiledMaterialInterfaceSchema = strict({
  id,
  role: compiledMaterialRoleSchema,
  parameters: z.array(compiledMaterialParameterSchema),
  textureAssets: z.array(assetReferenceSchema).optional(),
  requiresModelVrm: z.literal(true).optional(),
  shaderOutput: z.enum(['sdr', 'sdr-and-linear-hdr']).optional(),
  modelTextureChannels: z
    .array(z.enum(['baseColor', 'metallicRoughness', 'normal', 'occlusion', 'emissive']))
    .max(5)
    .optional(),
}).superRefine((value, context) => {
  if (
    value.shaderOutput !== undefined &&
    value.role !== 'engine-2d' &&
    value.role !== 'engine-3d' &&
    value.role !== 'particle-draw'
  )
    context.addIssue({
      code: 'custom',
      path: ['shaderOutput'],
      message: 'shaderOutput requires the engine-2d, engine-3d or particle-draw role.',
    });
});
const materialApplicationParameterSourceSchema = z.discriminatedUnion('kind', [
  strict({ kind: z.literal('literal'), value: compiledMaterialParameterValueSchema }),
  strict({ kind: z.literal('property'), property: id }),
  strict({
    kind: z.literal('standard-facet'),
    facet: z.enum([
      'occurrence-time',
      'paint-width',
      'paint-height',
      'viewport-width',
      'viewport-height',
      'camera-zoom',
    ]),
  }),
]);
export const compiledMaterialApplicationParameterOverrideSchema = strict({
  name: z.string().min(1),
  type: compiledMaterialParameterTypeSchema,
  source: materialApplicationParameterSourceSchema,
});
export const compiledMaterialApplicationTextureOverrideSchema = strict({
  name: z.string().min(1),
  source: assetReferenceSchema,
});
const roomReferenceSchema = typedReference('room');
const compiledAudioSpatialBindingSchema = audioSpatialBindingSchemaFor(
  roomReferenceSchema,
  characterReferenceSchema,
).superRefine(validateAudioSpatialBinding);
const sceneReferenceSchema = typedReference('scene');
const scriptReferenceSchema = typedReference('script');
const propertyReferenceSchema = typedReference('property');
const traitReferenceSchema = typedReference('trait');
const verbReferenceSchema = typedReference('verb');
const featureReferenceSchema = z.discriminatedUnion('ownerKind', [
  strict({ ownerKind: z.literal('room'), room: roomReferenceSchema, featureId: id }),
  strict({
    ownerKind: z.literal('interactable'),
    interactable: interactableReferenceSchema,
    featureId: id,
  }),
]);
export const compiledInteractionSubjectSchema = z.discriminatedUnion('kind', [
  strict({ character: characterReferenceSchema, kind: z.literal('character') }),
  strict({ interactable: interactableReferenceSchema, kind: z.literal('interactable') }),
  strict({ feature: featureReferenceSchema, kind: z.literal('feature') }),
]);

const inventoryOwnerSchema = z.discriminatedUnion('kind', [
  strict({ kind: z.literal('project') }),
  strict({ kind: z.literal('character'), character: characterReferenceSchema }),
  strict({ kind: z.literal('interactable'), interactable: interactableReferenceSchema }),
  strict({ kind: z.literal('room-feature'), room: roomReferenceSchema, featureId: id }),
  strict({
    kind: z.literal('interactable-feature'),
    interactable: interactableReferenceSchema,
    featureId: id,
  }),
]);
const inventoryReferenceSchema = strict({ owner: inventoryOwnerSchema, inventoryId: id });

const interactionSlotOperandSchema = strict({ kind: z.literal('interaction-slot'), slotId: id });
const commandResultOperandSchema = strict({ kind: z.literal('command-result'), bindingId: id });
const interruptPayloadOperandSchema = strict({
  kind: z.literal('interrupt-payload'),
  fieldId: layoutContractIdSchema,
});
const compiledGameplayValueSchema = z.union([runtimeValueSchema, interruptPayloadOperandSchema]);
const interruptPayloadComparisonValueSchema = z.union([
  runtimeValueSchema,
  strict({ interactable: interactableReferenceSchema }),
]);
export const compiledGameplayIdentityOperandSchema = z.discriminatedUnion('kind', [
  strict({ kind: z.literal('room'), room: roomReferenceSchema }),
  strict({ kind: z.literal('character'), character: characterReferenceSchema }),
  strict({ kind: z.literal('interactable'), interactable: interactableReferenceSchema }),
  strict({ kind: z.literal('room-feature'), room: roomReferenceSchema, featureId: id }),
  strict({
    kind: z.literal('interactable-feature'),
    interactable: interactableReferenceSchema,
    featureId: id,
  }),
  strict({ kind: z.literal('current-room') }),
  interactionSlotOperandSchema,
  commandResultOperandSchema,
  interruptPayloadOperandSchema,
]);
export const compiledInteractableOperandSchema = z.discriminatedUnion('kind', [
  strict({ kind: z.literal('interactable'), interactable: interactableReferenceSchema }),
  interactionSlotOperandSchema,
  commandResultOperandSchema,
  interruptPayloadOperandSchema,
]);
export const compiledLocationSubjectOperandSchema = z.discriminatedUnion('kind', [
  strict({ kind: z.literal('character'), character: characterReferenceSchema }),
  strict({ kind: z.literal('interactable'), interactable: interactableReferenceSchema }),
  interactionSlotOperandSchema,
  commandResultOperandSchema,
  interruptPayloadOperandSchema,
]);
export const compiledRoomOperandSchema = z.discriminatedUnion('kind', [
  strict({ kind: z.literal('room'), room: roomReferenceSchema }),
  strict({ kind: z.literal('current-room') }),
  commandResultOperandSchema,
]);
export const compiledInventoryOwnerOperandSchema = z.discriminatedUnion('kind', [
  strict({ kind: z.literal('project') }),
  strict({ kind: z.literal('character'), character: characterReferenceSchema }),
  strict({ kind: z.literal('interactable'), interactable: interactableReferenceSchema }),
  strict({ kind: z.literal('room-feature'), room: roomReferenceSchema, featureId: id }),
  strict({
    kind: z.literal('interactable-feature'),
    interactable: interactableReferenceSchema,
    featureId: id,
  }),
  interactionSlotOperandSchema,
  commandResultOperandSchema,
  interruptPayloadOperandSchema,
]);
export const compiledInventoryOperandSchema = z.discriminatedUnion('kind', [
  strict({ kind: z.literal('inventory'), inventory: inventoryReferenceSchema }),
  strict({ kind: z.literal('player-inventory') }),
  strict({
    kind: z.literal('owner-inventory'),
    owner: compiledInventoryOwnerOperandSchema,
    inventoryId: id,
  }),
  commandResultOperandSchema,
]);
export const compiledLocationOperandSchema = z.discriminatedUnion('kind', [
  strict({ kind: z.literal('unplaced') }),
  strict({ kind: z.literal('room'), room: compiledRoomOperandSchema }),
  strict({ kind: z.literal('inventory'), inventory: compiledInventoryOperandSchema }),
]);
export const compiledInteractableMatcherSchema = strict({
  definition: interactableDefinitionReferenceSchema.optional(),
  traits: z.array(traitReferenceSchema),
  properties: z.array(strict({ propertyId: id, value: runtimeValueSchema })),
  exact: compiledInteractableOperandSchema.optional(),
});

export const compiledTextSourceSchema = z.discriminatedUnion('kind', [
  strict({ kind: z.literal('inline'), text: z.string() }),
  strict({ kind: z.literal('message'), id: z.number().int().nonnegative() }),
  strict({ kind: z.literal('lua-expression'), source: z.string().min(1) }),
]);

export const compiledTextSchema = strict({
  markup: z.enum(['plain', 'active-text']),
  source: compiledTextSourceSchema,
});

const compiledValueComparisonOperatorSchema = z.enum([
  'equal',
  'not-equal',
  'less',
  'less-equal',
  'greater',
  'greater-equal',
]);
const compiledPropertyComparisonOperatorSchema = z.enum([
  ...compiledValueComparisonOperatorSchema.options,
  'truthy',
  'falsy',
]);
export type CompiledCondition =
  | { kind: 'always' }
  | { kind: 'all'; conditions: CompiledCondition[] }
  | { kind: 'any'; conditions: CompiledCondition[] }
  | { kind: 'not'; condition: CompiledCondition }
  | { kind: 'profile-unlocked'; unlockId: string; unlocked?: boolean }
  | {
      kind: 'profile-property';
      propertyId: string;
      operator: z.infer<typeof compiledValueComparisonOperatorSchema>;
      value: unknown;
    }
  | {
      kind: 'global-property-comparison';
      operator: z.infer<typeof compiledPropertyComparisonOperatorSchema>;
      value?: z.infer<typeof runtimeValueSchema>;
      property: z.infer<typeof propertyReferenceSchema>;
    }
  | {
      kind: 'property-comparison';
      owner: z.infer<typeof compiledGameplayIdentityOperandSchema>;
      propertyId: string;
      operator: z.infer<typeof compiledPropertyComparisonOperatorSchema>;
      value?: z.infer<typeof runtimeValueSchema>;
    }
  | {
      kind: 'interrupt-payload-comparison';
      fieldId: string;
      operator: z.infer<typeof compiledPropertyComparisonOperatorSchema>;
      value?: z.infer<typeof interruptPayloadComparisonValueSchema>;
    }
  | {
      kind: 'trait-presence';
      owner: z.infer<typeof compiledGameplayIdentityOperandSchema>;
      trait: z.infer<typeof traitReferenceSchema>;
      present: boolean;
    }
  | {
      kind: 'location-comparison';
      subject: z.infer<typeof compiledLocationSubjectOperandSchema>;
      operator: 'equal' | 'not-equal';
      location: z.infer<typeof compiledLocationOperandSchema>;
    }
  | {
      kind: 'inventory-quantity-comparison';
      inventory: z.infer<typeof compiledInventoryOperandSchema>;
      matcher: z.infer<typeof compiledInteractableMatcherSchema>;
      operator: z.infer<typeof compiledValueComparisonOperatorSchema>;
      quantity: number;
    }
  | { kind: 'lua-predicate'; source: string };

export const compiledConditionSchema: z.ZodType<CompiledCondition> = z.lazy(() =>
  z.discriminatedUnion('kind', [
    strict({ kind: z.literal('always') }),
    strict({ kind: z.literal('all'), conditions: z.array(compiledConditionSchema) }),
    strict({ kind: z.literal('any'), conditions: z.array(compiledConditionSchema) }),
    strict({ kind: z.literal('not'), condition: compiledConditionSchema }),
    strict({ kind: z.literal('profile-unlocked'), unlockId: id, unlocked: z.boolean().optional() }),
    strict({
      kind: z.literal('profile-property'),
      propertyId: id,
      operator: compiledValueComparisonOperatorSchema,
      value: compiledLayoutPersistableValueSchema,
    }),
    strict({
      kind: z.literal('global-property-comparison'),
      operator: compiledPropertyComparisonOperatorSchema,
      value: runtimeValueSchema.optional(),
      property: propertyReferenceSchema,
    }),
    strict({
      kind: z.literal('property-comparison'),
      owner: compiledGameplayIdentityOperandSchema,
      propertyId: id,
      operator: compiledPropertyComparisonOperatorSchema,
      value: runtimeValueSchema.optional(),
    }),
    strict({
      kind: z.literal('interrupt-payload-comparison'),
      fieldId: layoutContractIdSchema,
      operator: compiledPropertyComparisonOperatorSchema,
      value: interruptPayloadComparisonValueSchema.optional(),
    }),
    strict({
      kind: z.literal('trait-presence'),
      owner: compiledGameplayIdentityOperandSchema,
      trait: traitReferenceSchema,
      present: z.boolean(),
    }),
    strict({
      kind: z.literal('location-comparison'),
      subject: compiledLocationSubjectOperandSchema,
      operator: z.enum(['equal', 'not-equal']),
      location: compiledLocationOperandSchema,
    }),
    strict({
      kind: z.literal('inventory-quantity-comparison'),
      inventory: compiledInventoryOperandSchema,
      matcher: compiledInteractableMatcherSchema,
      operator: compiledValueComparisonOperatorSchema,
      quantity: z.number().int().nonnegative().safe(),
    }),
    strict({ kind: z.literal('lua-predicate'), source: z.string().min(1) }),
  ]),
);

export const compiledEffectSchema = z.discriminatedUnion('kind', [
  strict({
    kind: z.literal('set-global-property'),
    property: propertyReferenceSchema,
    value: runtimeValueSchema,
  }),
  strict({ kind: z.literal('run-lua-effect'), source: z.string().min(1) }),
]);

const compiledGameplayConfigurationSourceSchema = z.discriminatedUnion('kind', [
  strict({ kind: z.literal('archetype'), archetype: archetypeReferenceSchema }),
  strict({ kind: z.literal('compiled-instance'), instance: compiledGameplayIdentityOperandSchema }),
  strict({
    kind: z.literal('effective-instance'),
    instance: compiledGameplayIdentityOperandSchema,
  }),
]);

export type CompiledGameplayCommand =
  | {
      id: string;
      kind: 'set-global-property';
      property: z.infer<typeof propertyReferenceSchema>;
      value: z.infer<typeof compiledGameplayValueSchema>;
    }
  | { id: string; kind: 'unset-global-property'; property: z.infer<typeof propertyReferenceSchema> }
  | { id: string; kind: 'unlock-profile-entry'; unlockId: string }
  | { id: string; kind: 'set-profile-property'; propertyId: string; value: unknown }
  | { id: string; kind: 'clear-profile-property'; propertyId: string }
  | {
      id: string;
      kind: 'set-property';
      owner: z.infer<typeof compiledGameplayIdentityOperandSchema>;
      property: z.infer<typeof propertyReferenceSchema>;
      value: z.infer<typeof compiledGameplayValueSchema>;
    }
  | {
      id: string;
      kind: 'unset-property';
      owner: z.infer<typeof compiledGameplayIdentityOperandSchema>;
      property: z.infer<typeof propertyReferenceSchema>;
    }
  | {
      id: string;
      kind: 'add-trait';
      owner: z.infer<typeof compiledGameplayIdentityOperandSchema>;
      trait: z.infer<typeof traitReferenceSchema>;
    }
  | {
      id: string;
      kind: 'remove-trait';
      owner: z.infer<typeof compiledGameplayIdentityOperandSchema>;
      trait: z.infer<typeof traitReferenceSchema>;
    }
  | {
      id: string;
      kind: 'set-enabled';
      subject: z.infer<typeof compiledLocationSubjectOperandSchema>;
      enabled: boolean;
    }
  | {
      id: string;
      kind: 'set-visible';
      subject: z.infer<typeof compiledLocationSubjectOperandSchema>;
      visible: boolean;
    }
  | {
      id: string;
      kind: 'move-instance';
      subject: z.infer<typeof compiledLocationSubjectOperandSchema>;
      location: z.infer<typeof compiledLocationOperandSchema>;
      roomPresentation?: 'resolve' | 'none' | 'drop';
      drop?: z.infer<typeof dropSelectionSchema>;
    }
  | {
      id: string;
      kind: 'create-room';
      source: z.infer<typeof compiledGameplayConfigurationSourceSchema>;
      result?: string;
    }
  | {
      id: string;
      kind: 'create-character';
      source: z.infer<typeof compiledGameplayConfigurationSourceSchema>;
      location: z.infer<typeof compiledLocationOperandSchema>;
      enabled: boolean;
      visible: boolean;
      result?: string;
    }
  | {
      id: string;
      kind: 'create-interactable';
      definition: z.infer<typeof interactableDefinitionReferenceSchema>;
      quantity: number;
      location: z.infer<typeof compiledLocationOperandSchema>;
      enabled: boolean;
      visible: boolean;
      roomPresentation?: 'resolve' | 'none';
      result?: string;
    }
  | {
      id: string;
      kind: 'destroy-instance';
      instance: z.infer<typeof compiledGameplayIdentityOperandSchema>;
    }
  | {
      id: string;
      kind: 'split-quantity';
      source: z.infer<typeof compiledInteractableOperandSchema>;
      quantity: number;
      result?: string;
    }
  | {
      id: string;
      kind: 'merge-quantity';
      receiver: z.infer<typeof compiledInteractableOperandSchema>;
      donor: z.infer<typeof compiledInteractableOperandSchema>;
    }
  | {
      id: string;
      kind: 'transfer-quantity';
      mode: 'exact';
      source: z.infer<typeof compiledInteractableOperandSchema>;
      quantity: number;
      location: z.infer<typeof compiledLocationOperandSchema>;
      result?: string;
    }
  | {
      id: string;
      kind: 'transfer-quantity';
      mode: 'aggregate';
      matcher: z.infer<typeof compiledInteractableMatcherSchema>;
      sourceInventory?: z.infer<typeof compiledInventoryOperandSchema>;
      quantity: number;
      location: z.infer<typeof compiledLocationOperandSchema>;
    }
  | {
      id: string;
      kind: 'add-quantity';
      definition: z.infer<typeof interactableDefinitionReferenceSchema>;
      quantity: number;
      location: z.infer<typeof compiledLocationOperandSchema>;
    }
  | {
      id: string;
      kind: 'consume-quantity';
      mode: 'exact';
      source: z.infer<typeof compiledInteractableOperandSchema>;
      quantity: number;
    }
  | {
      id: string;
      kind: 'consume-quantity';
      mode: 'aggregate';
      matcher: z.infer<typeof compiledInteractableMatcherSchema>;
      sourceInventory?: z.infer<typeof compiledInventoryOperandSchema>;
      quantity: number;
    }
  | {
      id: string;
      kind: 'present-inventory';
      inventory: z.infer<typeof compiledInventoryOperandSchema>;
      layout: z.infer<typeof layoutReferenceSchema> | null;
      useTriggerAnchor?: boolean;
      parentToTriggeringLayout?: boolean;
      coexist?: boolean;
    }
  | { id: string; kind: 'navigate-exit'; exitId: string }
  | { id: string; kind: 'change-room'; room: z.infer<typeof compiledRoomOperandSchema> }
  | { id: string; kind: 'call-scene'; scene: z.infer<typeof sceneReferenceSchema> }
  | { id: string; kind: 'call-dialogue'; dialogue: z.infer<typeof dialogueReferenceSchema> }
  | { id: string; kind: 'notify'; message: z.infer<typeof compiledTextSchema> }
  | { id: string; kind: 'run-lua'; source: string }
  | {
      id: string;
      kind: 'if';
      condition: CompiledCondition;
      then: CompiledGameplayCommand[];
      else: CompiledGameplayCommand[];
    };

const compiledQuantitySchema = z.number().int().positive().safe();
export const compiledGameplayCommandSchema: z.ZodType<CompiledGameplayCommand> = z.lazy(() =>
  z.union([
    strict({ id, kind: z.literal('unlock-profile-entry'), unlockId: id }),
    strict({
      id,
      kind: z.literal('set-profile-property'),
      propertyId: id,
      value: compiledLayoutPersistableValueSchema,
    }),
    strict({ id, kind: z.literal('clear-profile-property'), propertyId: id }),
    strict({
      id,
      kind: z.literal('set-global-property'),
      property: propertyReferenceSchema,
      value: compiledGameplayValueSchema,
    }),
    strict({ id, kind: z.literal('unset-global-property'), property: propertyReferenceSchema }),
    strict({
      id,
      kind: z.literal('set-property'),
      owner: compiledGameplayIdentityOperandSchema,
      property: propertyReferenceSchema,
      value: compiledGameplayValueSchema,
    }),
    strict({
      id,
      kind: z.literal('unset-property'),
      owner: compiledGameplayIdentityOperandSchema,
      property: propertyReferenceSchema,
    }),
    strict({
      id,
      kind: z.literal('add-trait'),
      owner: compiledGameplayIdentityOperandSchema,
      trait: traitReferenceSchema,
    }),
    strict({
      id,
      kind: z.literal('remove-trait'),
      owner: compiledGameplayIdentityOperandSchema,
      trait: traitReferenceSchema,
    }),
    strict({
      id,
      kind: z.literal('set-enabled'),
      subject: compiledLocationSubjectOperandSchema,
      enabled: z.boolean(),
    }),
    strict({
      id,
      kind: z.literal('set-visible'),
      subject: compiledLocationSubjectOperandSchema,
      visible: z.boolean(),
    }),
    strict({
      id,
      kind: z.literal('move-instance'),
      subject: compiledLocationSubjectOperandSchema,
      location: compiledLocationOperandSchema,
      roomPresentation: z.enum(['resolve', 'none', 'drop']).optional(),
      drop: dropSelectionSchema.optional(),
    }),
    strict({
      id,
      kind: z.literal('create-room'),
      source: compiledGameplayConfigurationSourceSchema,
      result: id.optional(),
    }),
    strict({
      id,
      kind: z.literal('create-character'),
      source: compiledGameplayConfigurationSourceSchema,
      location: compiledLocationOperandSchema,
      enabled: z.boolean(),
      visible: z.boolean(),
      result: id.optional(),
    }),
    strict({
      id,
      kind: z.literal('create-interactable'),
      definition: interactableDefinitionReferenceSchema,
      quantity: compiledQuantitySchema,
      location: compiledLocationOperandSchema,
      enabled: z.boolean(),
      visible: z.boolean(),
      roomPresentation: z.enum(['resolve', 'none']).optional(),
      result: id.optional(),
    }),
    strict({
      id,
      kind: z.literal('destroy-instance'),
      instance: compiledGameplayIdentityOperandSchema,
    }),
    strict({
      id,
      kind: z.literal('split-quantity'),
      source: compiledInteractableOperandSchema,
      quantity: compiledQuantitySchema,
      result: id.optional(),
    }),
    strict({
      id,
      kind: z.literal('merge-quantity'),
      receiver: compiledInteractableOperandSchema,
      donor: compiledInteractableOperandSchema,
    }),
    strict({
      id,
      kind: z.literal('transfer-quantity'),
      mode: z.literal('exact'),
      source: compiledInteractableOperandSchema,
      quantity: compiledQuantitySchema,
      location: compiledLocationOperandSchema,
      result: id.optional(),
    }),
    strict({
      id,
      kind: z.literal('transfer-quantity'),
      mode: z.literal('aggregate'),
      matcher: compiledInteractableMatcherSchema,
      sourceInventory: compiledInventoryOperandSchema.optional(),
      quantity: compiledQuantitySchema,
      location: compiledLocationOperandSchema,
    }),
    strict({
      id,
      kind: z.literal('add-quantity'),
      definition: interactableDefinitionReferenceSchema,
      quantity: compiledQuantitySchema,
      location: compiledLocationOperandSchema,
    }),
    strict({
      id,
      kind: z.literal('consume-quantity'),
      mode: z.literal('exact'),
      source: compiledInteractableOperandSchema,
      quantity: compiledQuantitySchema,
    }),
    strict({
      id,
      kind: z.literal('consume-quantity'),
      mode: z.literal('aggregate'),
      matcher: compiledInteractableMatcherSchema,
      sourceInventory: compiledInventoryOperandSchema.optional(),
      quantity: compiledQuantitySchema,
    }),
    strict({
      id,
      kind: z.literal('present-inventory'),
      inventory: compiledInventoryOperandSchema,
      layout: layoutReferenceSchema.nullable(),
      useTriggerAnchor: z.boolean().optional(),
      parentToTriggeringLayout: z.boolean().optional(),
      coexist: z.boolean().optional(),
    }),
    strict({ id, kind: z.literal('navigate-exit'), exitId: id }),
    strict({ id, kind: z.literal('change-room'), room: compiledRoomOperandSchema }),
    strict({ id, kind: z.literal('call-scene'), scene: sceneReferenceSchema }),
    strict({ id, kind: z.literal('call-dialogue'), dialogue: dialogueReferenceSchema }),
    strict({ id, kind: z.literal('notify'), message: compiledTextSchema }),
    strict({ id, kind: z.literal('run-lua'), source: z.string().min(1) }),
    strict({
      id,
      kind: z.literal('if'),
      condition: compiledConditionSchema,
      // oxlint-disable-next-line unicorn/no-thenable -- `then` is the canonical Gameplay Command wire field.
      then: z.array(compiledGameplayCommandSchema),
      else: z.array(compiledGameplayCommandSchema),
    }),
  ]),
);

export const compiledFlowTargetSchema = z.discriminatedUnion('kind', [
  strict({ kind: z.literal('scene'), scene: sceneReferenceSchema }),
  strict({ kind: z.literal('dialogue'), dialogue: dialogueReferenceSchema }),
  strict({ kind: z.literal('room'), room: roomReferenceSchema }),
  strict({ kind: z.literal('return') }),
  strict({ kind: z.literal('end') }),
]);

const compiledEntrypointSchema = z.discriminatedUnion('kind', [
  strict({ kind: z.literal('scene'), scene: sceneReferenceSchema }),
  strict({ kind: z.literal('dialogue'), dialogue: dialogueReferenceSchema }),
  strict({ kind: z.literal('room'), room: roomReferenceSchema }),
]);

const flowPredictionDependencySchema = z.discriminatedUnion('kind', [
  strict({ kind: z.literal('asset'), asset: assetReferenceSchema }),
  strict({
    kind: z.literal('audio'),
    asset: assetReferenceSchema,
    purpose: z.enum(['music', 'ambience', 'voice', 'sound-effect', 'ui-sound']),
  }),
  strict({
    kind: z.literal('character'),
    character: characterReferenceSchema,
    profileId: id.nullable(),
    poseId: id.nullable(),
    expressionId: id.nullable(),
    appearanceId: id.nullable(),
  }),
  strict({ kind: z.literal('layout'), layout: layoutReferenceSchema }),
  strict({ kind: z.literal('material'), material: materialReferenceSchema }),
  strict({ kind: z.literal('room'), room: roomReferenceSchema }),
]);

const flowPredictionPointSchema = z.discriminatedUnion('kind', [
  strict({ kind: z.literal('scene-entry'), scene: sceneReferenceSchema }),
  strict({ kind: z.literal('scene-step'), scene: sceneReferenceSchema, stepId: id }),
  strict({ kind: z.literal('scene-terminal'), scene: sceneReferenceSchema }),
  strict({ kind: z.literal('dialogue-entry'), dialogue: dialogueReferenceSchema }),
  strict({
    kind: z.literal('dialogue-position'),
    dialogue: dialogueReferenceSchema,
    blockId: id,
    segmentId: id.optional(),
    edgeId: id.optional(),
    stage: z.enum([
      'enter-block',
      'present-segment',
      'apply-segment-effects',
      'present-choices',
      'apply-choice-effects',
      'follow-edge',
    ]),
    cursor: z.number().int().nonnegative(),
  }),
  strict({ kind: z.literal('dialogue-terminal'), dialogue: dialogueReferenceSchema }),
  strict({
    kind: z.literal('room-lifecycle'),
    room: roomReferenceSchema,
    stage: z.enum(['before-leave', 'before-enter', 'presentation', 'after-leave', 'after-enter']),
  }),
  strict({
    kind: z.literal('interaction-rule'),
    interaction: interactionReferenceSchema,
    ruleId: id,
  }),
  strict({ kind: z.literal('verb-default'), verb: verbReferenceSchema }),
  strict({ kind: z.literal('undefined-interaction') }),
  strict({ kind: z.literal('resident-layout'), layout: layoutReferenceSchema }),
]);

const flowPredictionHintTargetSchema = z.discriminatedUnion('kind', [
  strict({ kind: z.literal('asset'), asset: assetReferenceSchema }),
  strict({ kind: z.literal('scene'), scene: sceneReferenceSchema }),
  strict({ kind: z.literal('dialogue'), dialogue: dialogueReferenceSchema }),
  strict({ kind: z.literal('room'), room: roomReferenceSchema }),
  strict({ kind: z.literal('layout'), layout: layoutReferenceSchema }),
]);

const flowPredictionSupplementalHintSchema = strict({
  id,
  target: flowPredictionHintTargetSchema,
  // Generated optimization/tooling metadata. Authoring Project data persists only the semantic
  // target and attachment; this slice projection is regenerated atomically with the compiled
  // Flow Prediction Index so editor tooling never needs to reimplement traversal semantics.
  potentialExpansionSlices: z.array(z.number().int().nonnegative()).optional(),
  attachment: z.discriminatedUnion('kind', [
    strict({ kind: z.literal('point'), slice: z.number().int().nonnegative() }),
    strict({
      kind: z.literal('room'),
      room: roomReferenceSchema,
      scope: z.enum(['entry-path', 'resident']),
    }),
  ]),
});

type FlowPredictionCommand =
  | {
      commandId?: string;
      kind: 'set-global-property';
      property: z.infer<typeof propertyReferenceSchema>;
      value: z.infer<typeof runtimeValueSchema>;
    }
  | {
      commandId?: string;
      kind: 'set-identity-property';
      owner: z.infer<typeof compiledGameplayIdentityOperandSchema>;
      property: z.infer<typeof propertyReferenceSchema>;
      value: z.infer<typeof runtimeValueSchema>;
    }
  | {
      commandId?: string;
      kind: 'set-trait-presence';
      owner: z.infer<typeof compiledGameplayIdentityOperandSchema>;
      trait: z.infer<typeof traitReferenceSchema>;
      present: boolean;
    }
  | {
      commandId?: string;
      kind: 'set-location';
      subject: z.infer<typeof compiledLocationSubjectOperandSchema>;
      location: z.infer<typeof compiledLocationOperandSchema>;
    }
  | {
      commandId?: string;
      kind: 'invalidate-global-property';
      property: z.infer<typeof propertyReferenceSchema>;
    }
  | { commandId?: string; kind: 'invalidate-condition-facts' }
  | { commandId?: string; kind: 'invalidate-prediction-state' }
  | { commandId?: string; kind: 'call-scene'; scene: z.infer<typeof sceneReferenceSchema> }
  | {
      commandId?: string;
      kind: 'start-detached-scene';
      scene: z.infer<typeof sceneReferenceSchema>;
    }
  | { commandId?: string; kind: 'call-dialogue'; dialogue: z.infer<typeof dialogueReferenceSchema> }
  | { commandId?: string; kind: 'enter-room'; room: z.infer<typeof roomReferenceSchema> }
  | { commandId?: string; kind: 'opaque' }
  | {
      commandId?: string;
      kind: 'if';
      condition: CompiledCondition;
      thenCommands: FlowPredictionCommand[];
      elseCommands: FlowPredictionCommand[];
    };

const flowPredictionCommandSchema: z.ZodType<FlowPredictionCommand> = z.lazy(() =>
  z.discriminatedUnion('kind', [
    strict({
      commandId: id.optional(),
      kind: z.literal('set-global-property'),
      property: propertyReferenceSchema,
      value: runtimeValueSchema,
    }),
    strict({
      commandId: id.optional(),
      kind: z.literal('set-identity-property'),
      owner: compiledGameplayIdentityOperandSchema,
      property: propertyReferenceSchema,
      value: runtimeValueSchema,
    }),
    strict({
      commandId: id.optional(),
      kind: z.literal('set-trait-presence'),
      owner: compiledGameplayIdentityOperandSchema,
      trait: traitReferenceSchema,
      present: z.boolean(),
    }),
    strict({
      commandId: id.optional(),
      kind: z.literal('set-location'),
      subject: compiledLocationSubjectOperandSchema,
      location: compiledLocationOperandSchema,
    }),
    strict({
      commandId: id.optional(),
      kind: z.literal('invalidate-global-property'),
      property: propertyReferenceSchema,
    }),
    strict({ commandId: id.optional(), kind: z.literal('invalidate-condition-facts') }),
    strict({ commandId: id.optional(), kind: z.literal('invalidate-prediction-state') }),
    strict({
      commandId: id.optional(),
      kind: z.literal('call-scene'),
      scene: sceneReferenceSchema,
    }),
    strict({
      commandId: id.optional(),
      kind: z.literal('start-detached-scene'),
      scene: sceneReferenceSchema,
    }),
    strict({
      commandId: id.optional(),
      kind: z.literal('call-dialogue'),
      dialogue: dialogueReferenceSchema,
    }),
    strict({ commandId: id.optional(), kind: z.literal('enter-room'), room: roomReferenceSchema }),
    strict({ commandId: id.optional(), kind: z.literal('opaque') }),
    strict({
      commandId: id.optional(),
      kind: z.literal('if'),
      condition: compiledConditionSchema,
      thenCommands: z.array(flowPredictionCommandSchema),
      elseCommands: z.array(flowPredictionCommandSchema),
    }),
  ]),
);

const flowPredictionControlSchema = z.discriminatedUnion('kind', [
  strict({ kind: z.literal('sequential'), successor: z.number().int().nonnegative().nullable() }),
  strict({
    kind: z.literal('branch'),
    branches: z.array(
      strict({ condition: compiledConditionSchema, target: z.number().int().nonnegative() }),
    ),
    fallback: z.number().int().nonnegative(),
  }),
  strict({
    kind: z.literal('choice'),
    options: z.array(
      strict({
        optionId: id,
        condition: compiledConditionSchema.optional(),
        programs: z.array(z.array(flowPredictionCommandSchema)),
        target: z.number().int().nonnegative(),
      }),
    ),
  }),
]);

export const flowPredictionIndexSchema = strict({
  dependencyGroups: z.array(z.array(flowPredictionDependencySchema)),
  supplementalHints: z.array(flowPredictionSupplementalHintSchema).optional(),
  slices: z.array(
    strict({
      point: flowPredictionPointSchema,
      resumePoints: z.array(flowPredictionPointSchema).optional(),
      dependencyGroups: z.array(z.number().int().nonnegative()),
      condition: compiledConditionSchema.optional(),
      conditionFalseSuccessor: z.number().int().nonnegative().nullable(),
      control: flowPredictionControlSchema,
      frontier: z.enum(['normal', 'short-wait', 'strong-wait', 'decision']),
      program: z.array(flowPredictionCommandSchema),
    }),
  ),
});

const propertyAssignmentSchema = strict({ propertyId: id, value: runtimeValueSchema });
const ownerPropertyContractSchema = strict({
  id,
  label: z.string().min(1),
  description: z.string(),
  type: z.enum(['boolean', 'integer', 'number', 'string', 'enum', 'message']),
  nullable: z.boolean(),
  enumValues: z.array(z.string().min(1)),
  defaultValue: runtimeValueSchema.optional(),
});
const instanceLocalPropertySchema = strict({
  ...ownerPropertyContractSchema.shape,
  value: runtimeValueSchema,
});
const propertyBearingDefinition = {
  id,
  traits: z.array(id),
  propertyAssignments: z.array(propertyAssignmentSchema),
};

const propertyOwnerKindSchema = z.enum(['room', 'character', 'interactable', 'feature']);
const exactPropertyOwnerSchema = z.discriminatedUnion('kind', [
  strict({ kind: z.literal('room'), room: roomReferenceSchema }),
  strict({ kind: z.literal('character'), character: characterReferenceSchema }),
  strict({ kind: z.literal('interactable'), interactable: interactableReferenceSchema }),
]);

const inventoryDefinitionSchema = strict({ id, label: z.string().min(1) });

const featureDefinitionSchema = strict({
  ...propertyBearingDefinition,
  properties: z.array(ownerPropertyContractSchema),
  label: z.string().min(1),
  inventories: z.array(inventoryDefinitionSchema),
});

const traitPropertySchema = strict({
  id,
  label: z.string().min(1),
  description: z.string(),
  type: z.enum(['boolean', 'integer', 'number', 'string', 'enum', 'message']),
  nullable: z.boolean(),
  enumValues: z.array(z.string().min(1)),
  defaultValue: runtimeValueSchema.optional(),
});
const traitDefinitionSchema = strict({
  description: z.string(),
  id,
  label: z.string().min(1),
  ownerKinds: z.array(propertyOwnerKindSchema).min(1),
  properties: z.array(traitPropertySchema),
});

const propertyDefinitionCommon = {
  description: z.string(),
  enumValues: z.array(z.string().min(1)),
  id,
  label: z.string().min(1),
  nullable: z.boolean(),
  type: z.enum(['boolean', 'integer', 'number', 'string', 'enum', 'message']),
};

const propertyDefinitionSchema = z.union([
  strict({
    ...propertyDefinitionCommon,
    defaultValue: runtimeValueSchema,
    scope: z.literal('global'),
  }),
  strict({
    ...propertyDefinitionCommon,
    owner: exactPropertyOwnerSchema,
    scope: z.literal('identity'),
  }),
]);

const vector2Schema = strict({ x: finiteNumber, y: finiteNumber });
const normalizedRectSchema = strict({
  height: finiteNumber.positive().max(1),
  width: finiteNumber.positive().max(1),
  x: finiteNumber.min(0).max(1),
  y: finiteNumber.min(0).max(1),
}).superRefine((bounds, context) => {
  if (bounds.x + bounds.width > 1)
    context.addIssue({
      code: 'custom',
      path: ['width'],
      message: 'Rectangle exceeds image width.',
    });
  if (bounds.y + bounds.height > 1)
    context.addIssue({
      code: 'custom',
      path: ['height'],
      message: 'Rectangle exceeds image height.',
    });
});
const compiledStageMountShape = {
  slotId: id,
  stage: typedReference('stage'),
  order: z.number().int().min(-2147483648).max(2147483647).optional(),
  bounds: normalizedRectSchema.optional(),
  visible: z.boolean().optional(),
  admitsInput: z.boolean().optional(),
  duringModalActivity: z.enum(['hide', 'visible']).optional(),
};
const compiledHotspotMotionKeyframeSchema = strict({
  timeMs: z.number().int().nonnegative(),
  interpolation: z.enum(['hold', 'linear']),
  active: z.boolean(),
  bounds: normalizedRectSchema,
});
const compiledHotspotMotionTrackSchema = strict({
  motionId: id,
  keyframes: z.array(compiledHotspotMotionKeyframeSchema).min(1),
});
const layoutScaleInheritanceSchema = z.enum(['inherit', 'ignore']);
const layoutScalePolicySchema = strict({
  ui: layoutScaleInheritanceSchema,
  text: layoutScaleInheritanceSchema,
});
const layoutScaleOverridesSchema = strict({
  ui: layoutScaleInheritanceSchema.optional(),
  text: layoutScaleInheritanceSchema.optional(),
});
const cursorSystemNameSchema = z.enum([
  'default',
  'pointer',
  'text',
  'wait',
  'progress',
  'crosshair',
  'move',
  'not-allowed',
  'ns-resize',
  'ew-resize',
  'nesw-resize',
  'nwse-resize',
]);
const cursorTargetSchema = z.discriminatedUnion('kind', [
  strict({ kind: z.literal('system'), cursor: cursorSystemNameSchema }),
  strict({ kind: z.literal('named'), id }),
  strict({ kind: z.literal('none') }),
]);

const hotspotHighlightSchema = z.discriminatedUnion('kind', [
  strict({ kind: z.literal('default') }),
  strict({
    kind: z.literal('material'),
    material: materialReferenceSchema,
    materialParameters: z.array(compiledMaterialApplicationParameterOverrideSchema).optional(),
    materialTextures: z.array(compiledMaterialApplicationTextureOverrideSchema).optional(),
  }),
  strict({ kind: z.literal('none') }),
]);
const roomHotspotTargetSchema = z.discriminatedUnion('kind', [
  strict({ kind: z.literal('none') }),
  strict({ kind: z.literal('owner-feature'), featureId: id }),
  strict({ kind: z.literal('subject'), subject: compiledInteractionSubjectSchema }),
  strict({ kind: z.literal('exit'), exitId: id }),
]);
const interactableHotspotTargetSchema = z.discriminatedUnion('kind', [
  strict({ kind: z.literal('none') }),
  strict({ kind: z.literal('owner') }),
  strict({ kind: z.literal('owner-feature'), featureId: id }),
  strict({ kind: z.literal('subject'), subject: compiledInteractionSubjectSchema }),
]);
const hotspotCommonShape = {
  id,
  label: z.string().min(1),
  condition: compiledConditionSchema,
  inputOrder: z.number().int(),
  highlight: hotspotHighlightSchema,
  cursor: cursorTargetSchema.nullable().default(null),
};
const roomHotspotRefSchema = strict({
  kind: z.literal('room-hotspot'),
  room: roomReferenceSchema,
  hotspotId: id,
});
const interactableHotspotRefSchema = strict({
  kind: z.literal('interactable-hotspot'),
  interactable: interactableReferenceSchema,
  hotspotId: id,
});
export const compiledHotspotRefSchema = z.discriminatedUnion('kind', [
  roomHotspotRefSchema,
  interactableHotspotRefSchema,
]);

const characterPresentationLayerSchema = strict({
  id,
  role: z.string().nullable(),
});
const characterLayerCompositionSchema = strict({
  layerId: id,
  material: materialReferenceSchema.nullable(),
  materialParameters: z.array(compiledMaterialApplicationParameterOverrideSchema).optional(),
  materialTextures: z.array(compiledMaterialApplicationTextureOverrideSchema).optional(),
  offset: vector2Schema,
  scale: finiteNumber.positive(),
  visual: compiledRasterVisualSchema.nullable(),
  anchor: vector2Schema,
  visible: z.boolean(),
});
const characterPoseSchema = strict({
  id,
  layers: z.array(characterLayerCompositionSchema),
});
const characterAnimationLayerFrameSchema = strict({
  layerId: id,
  material: materialReferenceSchema.nullable().optional(),
  materialParameters: z.array(compiledMaterialApplicationParameterOverrideSchema).optional(),
  materialTextures: z.array(compiledMaterialApplicationTextureOverrideSchema).optional(),
  visual: compiledRasterVisualSchema.nullable().optional(),
  offset: vector2Schema.optional(),
  scale: finiteNumber.positive().optional(),
  anchor: vector2Schema.optional(),
  visible: z.boolean().optional(),
});
const characterAnimationClipSchema = strict({
  id,
  clock: z.enum(['gameplay', 'unscaled-presentation']),
  frames: z
    .array(
      strict({
        durationMs: z.number().int().positive(),
        layers: z.array(characterAnimationLayerFrameSchema),
      }),
    )
    .min(1),
});
const layered2dCharacterProfileSchema = strict({
  id,
  kind: z.literal('layered-2d').optional(),
  layers: z.array(characterPresentationLayerSchema),
  defaultPoseId: id,
  poses: z.array(characterPoseSchema),
  animationClips: z.array(characterAnimationClipSchema).optional(),
  automaticAnimations: strict({
    blink: layered2dBlinkSchema.nullable(),
    speaking: strict({
      clipId: id,
      role: z.string().min(1),
      syncMode: z.enum(['auto', 'voice', 'text', 'always']).optional(),
      voiceThreshold: finiteNumber.min(0.005).max(0.5).optional(),
    }).nullable(),
  }).optional(),
});
const characterModelMaterialOverridesSchema = z.record(
  z.string().min(1),
  strict({
    material: materialReferenceSchema,
    parameters: z.array(compiledMaterialApplicationParameterOverrideSchema),
    textures: z.array(compiledMaterialApplicationTextureOverrideSchema),
  }),
);
const model3dCharacterProfileSchema = model3dProfileSchema
  .omit({
    label: true,
    asset: true,
    poses: true,
    materialOverrides: true,
    automaticAnimations: true,
  })
  .extend({
    asset: assetReferenceSchema,
    poses: z.array(
      model3dPoseSchema.omit({ label: true, clipAsset: true }).extend({
        clipAsset: assetReferenceSchema.optional(),
      }),
    ),
    materialOverrides: characterModelMaterialOverridesSchema.optional(),
    automaticAnimations: strict({
      blink: model3dBlinkSchema.nullable(),
      speaking: model3dSpeakingSchema.nullable(),
    }).optional(),
  });
const characterPresentationProfileSchema = z.union([
  layered2dCharacterProfileSchema,
  model3dCharacterProfileSchema,
]);
const characterLayerOverrideSchema = strict({
  layerId: id,
  material: materialReferenceSchema.nullable().optional(),
  materialParameters: z.array(compiledMaterialApplicationParameterOverrideSchema).optional(),
  materialTextures: z.array(compiledMaterialApplicationTextureOverrideSchema).optional(),
  visual: compiledRasterVisualSchema.nullable().optional(),
  visible: z.boolean().optional(),
});
const characterProfileLayerOverridesSchema = strict({
  profileId: id,
  layers: z.array(characterLayerOverrideSchema),
});

const characterExpressionSchema = strict({
  id,
  profiles: z.array(
    z.union([
      characterProfileLayerOverridesSchema,
      model3dExpressionOverrideSchema.extend({
        materialOverrides: characterModelMaterialOverridesSchema.optional(),
        clipAsset: assetReferenceSchema.optional(),
      }),
    ]),
  ),
});
const characterAppearanceSchema = strict({
  id,
  profiles: z.array(
    z.union([
      characterProfileLayerOverridesSchema,
      model3dAppearanceOverrideSchema.extend({
        materialOverrides: characterModelMaterialOverridesSchema.optional(),
      }),
    ]),
  ),
});
const characterIdleSchema = strict({
  id,
  kind: z.enum(['bob', 'sway', 'pulse']),
  amplitude: finiteNumber.nonnegative(),
  periodMs: z.number().int().positive(),
  clock: z.enum(['gameplay', 'unscaled-presentation']),
  profiles: characterIdleDataSchema.shape.profiles
    .unwrap()
    .element.extend({
      clipAsset: assetReferenceSchema.optional(),
    })
    .array()
    .optional(),
});
const characterGestureCueSchema = z.discriminatedUnion('kind', [
  strict({
    kind: z.literal('presentation'),
    id,
    atMs: z.number().int().nonnegative(),
    event: id,
  }),
  strict({
    kind: z.literal('audio'),
    id,
    atMs: z.number().int().nonnegative(),
    asset: assetReferenceSchema,
    gain: finiteNumber.min(0).max(1),
    pan: finiteNumber.min(-1).max(1),
  }),
]);
const characterGestureSchema = strict({
  id,
  profiles: z.array(
    z.union([
      strict({
        profileId: id,
        clipId: id,
        cues: z.array(characterGestureCueSchema),
      }),
      strict({
        profileId: id,
        clip: z.string().min(1),
        clipAsset: assetReferenceSchema.optional(),
        layerMask: z.string().min(1).optional(),
        fadeInMs: z.number().int().min(0).max(10000).optional(),
        fadeOutMs: z.number().int().min(0).max(10000).optional(),
        cues: z.array(characterGestureCueSchema),
      }),
    ]),
  ),
});

export const characterDefinitionSchema = strict({
  ...propertyBearingDefinition,
  properties: z.array(ownerPropertyContractSchema),
  defaults: strict({
    profileId: id,
    expressionId: id,
    appearanceId: id.nullable(),
    idleId: id.nullable().optional(),
  }),
  dialogue: strict({
    name: z.string(),
    nameColor: z.string().nullable(),
    styleClass: z.string(),
    textColor: z.string().nullable(),
    speechBlip: z
      .union([
        strict({ enabled: z.literal(false) }),
        speechBlipConfigSchema.extend({ asset: assetReferenceSchema }),
      ])
      .optional(),
  }),
  displayName: compiledTextSchema,
  expressions: z.array(characterExpressionSchema),
  appearances: z.array(characterAppearanceSchema),
  gestures: z.array(characterGestureSchema).optional(),
  idles: z.array(characterIdleSchema).optional(),
  profiles: z.array(characterPresentationProfileSchema),
  inventories: z.array(inventoryDefinitionSchema),
  initialWorldState: strict({
    enabled: z.boolean(),
    visible: z.boolean(),
    location: z.discriminatedUnion('kind', [
      strict({ kind: z.literal('unplaced') }),
      strict({ kind: z.literal('room'), room: roomReferenceSchema }),
    ]),
  }),
});

export const compiledCameraViewSchema = strict({
  center: vector2Schema,
  zoom: positiveFiniteNumber,
  rotationDegrees: finiteNumber,
});
const roomNavigationTransitionSchema = strict({
  kind: z.enum(['cut', 'fade', 'dissolve', 'material', 'camera-blend', 'camera-track']),
  durationMs: z.number().int().nonnegative(),
  color: z.string().nullable(),
  skippable: z.boolean(),
  resetContinuous: z.boolean().optional(),
  material: materialReferenceSchema.nullable().optional(),
  stage: typedReference('stage').nullable().optional(),
  track: typedReference('motion-track').nullable().optional(),
  easing: z.enum(['linear', 'ease-in', 'ease-out', 'ease-in-out']).optional(),
});
const roomExitSchema = strict({
  condition: compiledConditionSchema,
  direction: z.enum([
    'northwest',
    'north',
    'northeast',
    'west',
    'east',
    'southwest',
    'south',
    'southeast',
    'custom',
  ]),
  id,
  label: compiledTextSchema,
  target: roomReferenceSchema,
  transition: roomNavigationTransitionSchema.nullable(),
  onRejected: z.array(compiledGameplayCommandSchema),
});
const roomScriptHookMappingSchema = strict({
  hook: z.enum([
    'can-enter',
    'can-leave',
    'reject-enter',
    'reject-leave',
    'before-enter',
    'after-enter',
    'before-leave',
    'after-leave',
    'resolve',
  ]),
  handler: strict({
    module: scriptReferenceSchema,
    export: z.string().check(z.trim(), z.minLength(1)),
  }),
});
const compiledReachabilityMatchSchema = z.union([
  strict({ subject: compiledInteractionSubjectSchema }),
  strict({ slotGroup: id }),
  strict({ room: roomReferenceSchema }),
]);
const compiledReachabilityRuleSchema = z.union([
  strict({ match: compiledReachabilityMatchSchema, mode: z.enum(['full', 'visual-only']) }),
  strict({
    match: compiledReachabilityMatchSchema,
    mode: z.literal('distant'),
    verbs: z.array(verbReferenceSchema).min(1),
  }),
  strict({ match: compiledReachabilityMatchSchema, mode: z.literal('distant'), approachExit: id }),
]);
const roomDefinitionSchema = strict({
  ...propertyBearingDefinition,
  properties: z.array(ownerPropertyContractSchema),
  reachability: z.array(compiledReachabilityRuleSchema).optional(),
  description: compiledTextSchema,
  displayName: compiledTextSchema,
  exits: z.array(roomExitSchema),
  lifecycle: strict({
    canEnter: compiledConditionSchema,
    canLeave: compiledConditionSchema,
    beforeEnter: z.array(compiledGameplayCommandSchema),
    afterEnter: z.array(compiledGameplayCommandSchema),
    beforeLeave: z.array(compiledGameplayCommandSchema),
    afterLeave: z.array(compiledGameplayCommandSchema),
    onEnterRejected: z.array(compiledGameplayCommandSchema),
    onLeaveRejected: z.array(compiledGameplayCommandSchema),
  }),
  scriptHooks: z.array(roomScriptHookMappingSchema),
  features: z.array(featureDefinitionSchema),
});

const interactableLocationSchema = z.discriminatedUnion('kind', [
  strict({ kind: z.literal('inventory'), inventory: inventoryReferenceSchema }),
  strict({ kind: z.literal('unplaced') }),
  strict({ kind: z.literal('room'), room: roomReferenceSchema }),
]);
const interactableDefinitionSchema = strict({
  ...propertyBearingDefinition,
  displayName: compiledTextSchema,
  stackable: z.boolean(),
  stackLimit: z.number().int().positive().max(Number.MAX_SAFE_INTEGER).nullable(),
  properties: z.array(ownerPropertyContractSchema),
  features: z.array(featureDefinitionSchema),
  inventories: z.array(inventoryDefinitionSchema),
  presentation: strict({
    material: materialReferenceSchema.nullable(),
    materialParameters: z.array(compiledMaterialApplicationParameterOverrideSchema).optional(),
    materialTextures: z.array(compiledMaterialApplicationTextureOverrideSchema).optional(),
    visual: compiledRasterVisualSchema.nullable(),
    cursor: cursorTargetSchema.nullable().default(null),
    mesh: strict({
      primitive: z.enum(['box', 'plane']),
      size: z.tuple([positiveFiniteNumber, positiveFiniteNumber, positiveFiniteNumber]).optional(),
      texture: assetReferenceSchema.optional(),
      transparent: z.boolean().optional(),
    }).optional(),
    inputRegions: z
      .array(
        strict({
          ...hotspotCommonShape,
          target: interactableHotspotTargetSchema,
          shape: z.discriminatedUnion('kind', [
            strict({
              kind: z.literal('rect'),
              bounds: normalizedRectSchema,
              motionTracks: z.array(compiledHotspotMotionTrackSchema),
            }),
            strict({
              kind: z.literal('box'),
              minimum: z.tuple([finiteNumber, finiteNumber, finiteNumber]),
              maximum: z.tuple([finiteNumber, finiteNumber, finiteNumber]),
            }),
          ]),
          polygon: z
            .array(
              strict({
                x: z.number().finite().min(0).max(1),
                y: z.number().finite().min(0).max(1),
              }),
            )
            .min(3)
            .max(128)
            .optional(),
          alphaMask: assetReferenceSchema.optional(),
          alphaThreshold: z.number().finite().min(0).max(1).optional(),
          sampleVisualAlpha: z.boolean().optional(),
          hitTolerance: z.number().finite().min(0).max(64).optional(),
          maskMode: z.enum(['alpha', 'alpha-or-luminance', 'indexed']).optional(),
          maskIndex: z.number().int().min(1).max(255).optional(),
        }),
      )
      .max(128),
  }),
});
const interactableInstanceDeclarationSchema = strict({
  id,
  definition: interactableDefinitionReferenceSchema,
  location: interactableLocationSchema,
  enabled: z.boolean(),
  visible: z.boolean(),
  quantity: z.number().int().positive().max(Number.MAX_SAFE_INTEGER),
  traitAdds: z.array(id),
  traitRemoves: z.array(id),
  propertyOverrides: z.array(propertyAssignmentSchema),
  localProperties: z.array(instanceLocalPropertySchema),
  materialOverride: materialReferenceSchema.optional(),
  materialParameters: z.array(compiledMaterialApplicationParameterOverrideSchema).optional(),
  materialTextures: z.array(compiledMaterialApplicationTextureOverrideSchema).optional(),
  featureOverrides: z.array(
    strict({
      featureId: id,
      traitAdds: z.array(id),
      traitRemoves: z.array(id),
      propertyOverrides: z.array(propertyAssignmentSchema),
    }),
  ),
});

const archetypeDefinitionSchema = z.discriminatedUnion('instanceKind', [
  strict({
    id,
    instanceKind: z.literal('room'),
    configuration: roomDefinitionSchema.omit({ id: true }),
  }),
  strict({
    id,
    instanceKind: z.literal('character'),
    configuration: characterDefinitionSchema.omit({ id: true, initialWorldState: true }),
  }),
  strict({
    id,
    instanceKind: z.literal('interactable'),
    configuration: interactableDefinitionSchema.omit({ id: true }),
  }),
]);

export const interactionProgramSchema = strict({
  completion: compiledFlowTargetSchema,
  instructions: z.array(compiledGameplayCommandSchema),
  outcome: z.enum(['handled', 'unhandled']),
});
const subjectFamilySchema = z.enum(['character', 'interactable', 'feature']);
export const compiledSubjectSelectorSchema = z.discriminatedUnion('kind', [
  strict({ kind: z.literal('any-subject') }),
  strict({ kind: z.literal('family'), family: subjectFamilySchema }),
  strict({ kind: z.literal('trait'), trait: traitReferenceSchema }),
  strict({
    kind: z.literal('interactable-definition'),
    interactableDefinition: interactableDefinitionReferenceSchema,
  }),
  strict({
    kind: z.literal('interactable-feature'),
    interactableDefinition: interactableDefinitionReferenceSchema,
    featureId: id,
  }),
  strict({
    kind: z.literal('qualified-pattern'),
    family: subjectFamilySchema,
    pattern: z.string().min(2),
  }),
  strict({ kind: z.literal('exact'), subject: compiledInteractionSubjectSchema }),
]);
const interactionSlotSelectorSchema = strict({
  slotId: id,
  selectors: z.array(compiledSubjectSelectorSchema).min(1),
});
const interactionOfferSchema = strict({
  slotId: id,
  condition: compiledConditionSchema.optional(),
  rank: z.number().int(),
  primary: z.boolean(),
});
const interactionRuleSchema = strict({
  guard: compiledConditionSchema,
  id,
  priority: z.number().int(),
  slots: z.array(interactionSlotSelectorSchema),
  offer: interactionOfferSchema.nullable(),
  program: interactionProgramSchema,
  verb: verbReferenceSchema,
});
const interactionDefinitionSchema = strict({
  id,
  rules: z.array(interactionRuleSchema),
});
const verbSlotSchema = strict({
  id,
  label: compiledTextSchema,
  prompt: compiledTextSchema,
  selectors: z.array(compiledSubjectSelectorSchema).min(1),
});
const verbOfferSchema = strict({
  id,
  slotId: id,
  selectors: z.array(compiledSubjectSelectorSchema).min(1),
  condition: compiledConditionSchema.optional(),
  rank: z.number().int(),
  primary: z.boolean(),
});
const verbDefinitionSchema = strict({
  id,
  actionText: compiledTextSchema,
  completedCommandText: compiledTextSchema,
  slots: z.array(verbSlotSchema),
  bindingOrder: z.array(id),
  offers: z.array(verbOfferSchema),
  availability: compiledConditionSchema,
  defaultProgram: interactionProgramSchema,
});

const modelIndex = z.number().int().min(0).max(4294967295);
const spatialVec3Schema = z.tuple([finiteNumber, finiteNumber, finiteNumber]);
const modelSmoothMsSchema = modelIndex.optional();
const modelWorldPointSchema = strict({
  kind: z.literal('worldPoint'),
  position: spatialVec3Schema,
});
const modelStageNodeTargetSchema = strict({
  kind: z.literal('stageNode'),
  address: strict({
    compositionInstances: z.array(z.array(id).min(1).max(128)).max(16),
    terminal: z.array(id).min(1).max(128),
  }),
  offset: spatialVec3Schema.optional(),
});
const modelAnchorTargetSchema = strict({
  kind: z.literal('anchor'),
  anchor: id,
  offset: spatialVec3Schema.optional(),
});
const modelIkTargetSchema = z.discriminatedUnion('kind', [
  modelWorldPointSchema,
  modelStageNodeTargetSchema,
  modelAnchorTargetSchema,
]);
const modelGazeWeightSchema = finiteNumber.min(0).max(1).optional();
const modelGazeEyeOffsetSchema = strict({
  yaw: finiteNumber.min(-60).max(60),
  pitch: finiteNumber.min(-60).max(60),
});
const modelGazeIntentFields = {
  smoothMs: modelSmoothMsSchema,
  headWeight: modelGazeWeightSchema,
  neckWeight: modelGazeWeightSchema,
  chestWeight: modelGazeWeightSchema,
  eyeOffsetDeg: modelGazeEyeOffsetSchema.optional(),
};
const modelGazeSchema = z.discriminatedUnion('kind', [
  strict({ kind: z.literal('none'), ...modelGazeIntentFields }),
  strict({ kind: z.literal('activeCamera'), ...modelGazeIntentFields }),
  modelWorldPointSchema.extend(modelGazeIntentFields),
  modelStageNodeTargetSchema.extend(modelGazeIntentFields),
  modelAnchorTargetSchema.extend(modelGazeIntentFields),
]);
const modelIkSchema = strict({
  binding: z.union([
    strict({ limb: z.enum(['leftArm', 'rightArm', 'leftLeg', 'rightLeg']) }),
    strict({ start: modelIndex.max(1023), mid: modelIndex.max(1023), end: modelIndex.max(1023) }),
  ]),
  target: modelIkTargetSchema,
  poleVector: spatialVec3Schema.refine((v) => Math.abs(Math.hypot(...v) - 1) <= 1e-4).optional(),
  weight: finiteNumber.min(0).max(1).optional(),
  twistAngleDeg: finiteNumber.optional(),
  soften: finiteNumber.min(0).max(1).optional(),
  smoothMs: modelSmoothMsSchema,
});

const compiledStageMotionTrackSchema = z.discriminatedUnion('kind', [
  strict({ kind: z.literal('record'), id }),
  strict({ kind: z.literal('inline'), id }),
]);
// At most one value.
const compiledCameraLensSchema = strict({
  zoom: z.number().finite().positive().optional(),
  fovDeg: z.number().positive().lt(180).optional(),
  verticalSize: z.number().finite().positive().optional(),
});
// Shared by the Scene instruction and the Dialogue cue.
const compiledStageTransformChangeShape = {
  owner: z.enum(['invocation', 'active-room', 'runtime-session']),
  target: strict({
    slotId: id,
    address: strict({
      compositionInstances: z.array(z.array(id).min(1)).max(0),
      terminal: z.array(id).min(1).max(128),
    }),
  }),
  set: strict({
    position: z.tuple([finiteNumber, finiteNumber, finiteNumber]).optional(),
    rotationDeg: z.tuple([finiteNumber, finiteNumber, finiteNumber]).optional(),
    lookAt: strict({
      worldPoint: z.tuple([finiteNumber, finiteNumber, finiteNumber]).optional(),
      node: strict({
        compositionInstances: z.array(z.array(id).min(1)).max(0),
        terminal: z.array(id).min(1).max(128),
      }).optional(),
      offset: z.tuple([finiteNumber, finiteNumber, finiteNumber]).optional(),
      up: z.tuple([finiteNumber, finiteNumber, finiteNumber]),
    }).optional(),
    scale: z.tuple([finiteNumber, finiteNumber, finiteNumber]).optional(),
    lens: compiledCameraLensSchema.optional(),
  }),
  clear: z.array(z.enum(['position', 'rotation', 'scale', 'lens'])),
  resetAll: z.boolean(),
  durationMs: z.number().int().nonnegative(),
  easing: z.enum(['linear', 'ease-in', 'ease-out', 'ease-in-out']),
  clock: z.enum(['gameplay', 'unscaled']),
  skippable: z.boolean(),
  await: z.boolean(),
};
// Shared by the Scene instruction and the Dialogue cue.
const compiledCameraLensChangeShape = {
  owner: z.enum(['invocation', 'active-room', 'runtime-session']),
  target: strict({
    slotId: id,
    address: strict({
      compositionInstances: z.array(z.array(id).min(1)).max(0),
      terminal: z.array(id).min(1).max(128),
    }),
  }),
  // Empty with `clear`.
  set: compiledCameraLensSchema,
  clear: z.boolean(),
  durationMs: z.number().int().nonnegative(),
  easing: z.enum(['linear', 'ease-in', 'ease-out', 'ease-in-out']),
  clock: z.enum(['gameplay', 'unscaled']),
  skippable: z.boolean(),
  await: z.boolean(),
};
// Shared by the Scene instruction and the Dialogue cue.
const compiledStageCameraSelectionShape = {
  owner: z.enum(['invocation', 'active-room', 'runtime-session']),
  target: strict({ slotId: id, output: id.optional() }),
  selectionOwner: z.enum(['invocation', 'active-room', 'continuous', 'runtime-session']),
  camera: strict({
    compositionInstances: z.array(z.array(id).min(1)).max(0),
    terminal: z.array(id).min(1).max(128),
  }).optional(),
  clear: z.literal(true).optional(),
  durationMs: z.number().int().nonnegative(),
  easing: z.enum(['linear', 'ease-in', 'ease-out', 'ease-in-out']),
  clock: z.enum(['gameplay', 'unscaled']),
  skippable: z.boolean(),
  await: z.boolean(),
};
const sceneInstructionCommon = { condition: compiledConditionSchema.optional(), id };
const compiledSceneInputBindingSchema = strict({ inputId: id, value: runtimeValueSchema });
const compiledMaterialOccurrenceTargetSchema = z.discriminatedUnion('kind', [
  strict({ kind: z.literal('background') }),
  strict({
    kind: z.literal('actor'),
    slotId: id,
    layerId: id,
  }),
  strict({ kind: z.literal('layout'), slot: z.enum(['hud', 'dialogue-box', 'overlay', 'custom']) }),
  strict({ kind: z.literal('postprocess'), instanceId: id }),
]);
const transitionGroupChildSchema = z.discriminatedUnion('kind', [
  strict({
    asset: assetReferenceSchema.nullable(),
    color: z.string().nullable(),
    fit: z.enum(['cover', 'contain', 'stretch', 'center']),
    id,
    kind: z.literal('set-background'),
    material: materialReferenceSchema.nullable(),
    materialParameters: z.array(compiledMaterialApplicationParameterOverrideSchema).optional(),
    materialTextures: z.array(compiledMaterialApplicationTextureOverrideSchema).optional(),
  }),
  strict({ id, kind: z.literal('clear-background') }),
  strict({
    action: z.enum(['show', 'hide', 'move', 'profile', 'pose', 'expression', 'appearance']),
    character: characterReferenceSchema,
    profileId: id.nullable(),
    expressionId: id.nullable(),
    appearanceId: id.nullable(),
    id,
    kind: z.literal('actor-cue'),
    offset: vector2Schema,
    poseId: id.nullable(),
    position: z.enum(['left', 'center', 'right', 'custom']),
    scale: finiteNumber.positive(),
    weight: expressionWeightSchema,
    slotId: id,
  }),
  strict({
    action: z.enum(['show', 'hide', 'swap']),
    id,
    kind: z.literal('set-layout'),
    layout: layoutReferenceSchema.nullable(),
    plane: z.literal('world-overlay'),
    scaleOverrides: layoutScaleOverridesSchema.optional(),
    slot: z.enum(['overlay', 'custom']),
  }),
]);
const sceneCharacterLocationSchema = z.discriminatedUnion('kind', [
  strict({ kind: z.literal('unplaced') }),
  strict({ kind: z.literal('room'), room: roomReferenceSchema }),
]);
const sceneGameplayInstanceRefSchema = z.discriminatedUnion('kind', [
  strict({ kind: z.literal('room'), room: roomReferenceSchema }),
  strict({ kind: z.literal('character'), character: characterReferenceSchema }),
  strict({ kind: z.literal('interactable'), interactable: interactableReferenceSchema }),
]);
const sceneInstanceConfigurationSourceSchema = z.discriminatedUnion('kind', [
  strict({ kind: z.literal('archetype'), archetype: archetypeReferenceSchema }),
  strict({ kind: z.literal('compiled-instance'), instance: sceneGameplayInstanceRefSchema }),
  strict({ kind: z.literal('effective-instance'), instance: sceneGameplayInstanceRefSchema }),
]);
const sceneRuntimeWorldOperationSchema = z.discriminatedUnion('kind', [
  strict({ kind: z.literal('create-room'), source: sceneInstanceConfigurationSourceSchema }),
  strict({
    kind: z.literal('create-character'),
    source: sceneInstanceConfigurationSourceSchema,
    location: sceneCharacterLocationSchema,
    enabled: z.boolean(),
    visible: z.boolean(),
  }),
  strict({
    kind: z.literal('create-interactable'),
    definition: interactableDefinitionReferenceSchema,
    quantity: compiledQuantitySchema,
    location: interactableLocationSchema,
    enabled: z.boolean(),
    visible: z.boolean(),
    roomPresentation: z.enum(['resolve', 'none']),
  }),
  strict({
    kind: z.literal('replace-configuration'),
    instance: sceneGameplayInstanceRefSchema,
    source: sceneInstanceConfigurationSourceSchema,
  }),
  strict({ kind: z.literal('clear-configuration'), instance: sceneGameplayInstanceRefSchema }),
  strict({
    kind: z.literal('retarget-room-exit'),
    room: roomReferenceSchema,
    exitId: id,
    target: roomReferenceSchema,
  }),
  strict({ kind: z.literal('destroy-instance'), instance: sceneGameplayInstanceRefSchema }),
]);
const sceneInteractionBindingSchema = strict({
  slotId: id,
  subject: compiledInteractionSubjectSchema,
});
const sceneInstructionSchema = z.discriminatedUnion('kind', [
  strict({
    ...sceneInstructionCommon,
    owner: z.enum(['invocation', 'active-room', 'runtime-session']),
    asset: assetReferenceSchema.nullable(),
    color: z.string().nullable(),
    durationMs: z.number().int().nonnegative(),
    fit: z.enum(['cover', 'contain', 'stretch', 'center']),
    kind: z.literal('set-background'),
    material: materialReferenceSchema.nullable(),
    materialParameters: z.array(compiledMaterialApplicationParameterOverrideSchema).optional(),
    materialTextures: z.array(compiledMaterialApplicationTextureOverrideSchema).optional(),
    skippable: z.boolean(),
    transition: z.enum(['none', 'fade', 'cut']),
    waitForCompletion: z.boolean(),
  }),
  strict({
    ...sceneInstructionCommon,
    action: z.enum(['show', 'hide', 'move', 'profile', 'pose', 'expression', 'appearance']),
    character: characterReferenceSchema,
    durationMs: z.number().int().nonnegative(),
    profileId: id.nullable(),
    expressionId: id.nullable(),
    appearanceId: id.nullable(),
    kind: z.literal('actor-cue'),
    owner: z.enum(['invocation', 'active-room', 'runtime-session']),
    offset: vector2Schema,
    poseId: id.nullable(),
    position: z.enum(['left', 'center', 'right', 'custom']),
    scale: finiteNumber.positive(),
    weight: expressionWeightSchema,
    skippable: z.boolean(),
    slotId: id,
    transition: z.enum(['none', 'fade', 'slide']),
    waitForCompletion: z.boolean(),
  }),
  strict({
    ...sceneInstructionCommon,
    autosaveSafePoint: z.boolean(),
    inputs: z.array(compiledSceneInputBindingSchema),
    kind: z.literal('call-scene'),
    scene: sceneReferenceSchema,
  }),
  strict({
    ...sceneInstructionCommon,
    autosaveSafePoint: z.boolean(),
    inputs: z.array(compiledSceneInputBindingSchema),
    kind: z.literal('start-detached-scene'),
    owner: z.enum(['flow', 'active-room', 'runtime-session']),
    scene: sceneReferenceSchema,
  }),
  strict({
    ...sceneInstructionCommon,
    autosaveSafePoint: z.boolean(),
    dialogue: dialogueReferenceSchema,
    kind: z.literal('call-dialogue'),
    startBlockId: id.nullable(),
  }),
  strict({
    ...sceneInstructionCommon,
    autosaveSafePoint: z.boolean(),
    kind: z.literal('resume-dialogue'),
  }),
  strict({
    ...sceneInstructionCommon,
    autosaveSafePoint: z.boolean(),
    kind: z.literal('show-text'),
    seenTracking: z.enum(['normal', 'never']).optional(),
    seenKey: z.string().min(1).optional(),
    speaker: characterReferenceSchema.nullable(),
    text: compiledTextSchema,
    wait: z.enum(['input', 'immediate']),
  }),
  strict({
    ...sceneInstructionCommon,
    action: z.enum(['play', 'stop', 'fade-in', 'fade-out']),
    asset: assetReferenceSchema.nullable(),
    purpose: z.enum(['music', 'ambience', 'voice', 'sound-effect', 'ui-sound']),
    lifetime: z.enum(['desired-loop', 'one-shot']),
    pausePolicy: z.enum(['gameplay', 'owner', 'unscaled']),
    gain: finiteNumber.min(0).max(1),
    pan: finiteNumber.min(-1).max(1),
    spatialBinding: compiledAudioSpatialBindingSchema.nullable(),
    fadeMs: z.number().int().nonnegative(),
    kind: z.literal('audio-cue'),
    owner: z.enum(['invocation', 'active-room', 'runtime-session']),
    waitForCompletion: z.boolean(),
    causality: z.enum(['causal', 'disposable']),
    synchronized: z.boolean(),
    skipBehavior: z.enum(['stop', 'suppress', 'play']),
    instanceId: id.nullable(),
    replacementGroup: id.nullable(),
    loopRange: audioLoopOverrideSchema.optional(),
    startMs: audioStartMsSchema.optional(),
    speaker: characterReferenceSchema.nullable().optional(),
    speechSync: z.boolean().optional(),
    duck: z.boolean().optional(),
  }).superRefine(validateAudioCueTiming),
  audioFilterMutationSchemaFor(
    {
      ...sceneInstructionCommon,
      kind: z.literal('audio-filter'),
      owner: z.enum(['invocation', 'active-room', 'runtime-session']),
    },
    compiledAudioFilterTargetSchema,
    true,
  ),
  strict({
    ...sceneInstructionCommon,
    kind: z.literal('gameplay-effect-batch'),
    operations: z.array(compiledGameplayCommandSchema).min(1),
  }),
  strict({
    ...sceneInstructionCommon,
    kind: z.literal('runtime-world-transaction'),
    operations: z.array(sceneRuntimeWorldOperationSchema).min(1),
  }),
  strict({
    ...sceneInstructionCommon,
    kind: z.literal('directed-room-change'),
    room: roomReferenceSchema,
  }),
  strict({
    ...sceneInstructionCommon,
    kind: z.literal('navigation-attempt'),
    room: roomReferenceSchema,
    exitId: id,
  }),
  strict({
    ...sceneInstructionCommon,
    kind: z.literal('call-interaction'),
    verb: verbReferenceSchema,
    bindings: z.array(sceneInteractionBindingSchema),
  }),
  strict({
    ...sceneInstructionCommon,
    autosaveSafePoint: z.boolean(),
    kind: z.literal('run-lua'),
    mayYield: z.boolean(),
    source: z.string().min(1),
  }),
  strict({
    ...sceneInstructionCommon,
    durationMs: z.number().int().nonnegative(),
    kind: z.literal('wait-duration'),
    skippable: z.boolean(),
  }),
  strict({ ...sceneInstructionCommon, kind: z.literal('wait-input'), skippable: z.boolean() }),
  strict({
    ...sceneInstructionCommon,
    kind: z.literal('wait-condition'),
    waitCondition: compiledConditionSchema,
    skippable: z.boolean(),
  }),
  strict({
    ...sceneInstructionCommon,
    eventId: id,
    kind: z.literal('wait-operation'),
    skippable: z.boolean(),
  }),
  strict({
    ...sceneInstructionCommon,
    eventId: id,
    kind: z.literal('wait-audio'),
    skippable: z.boolean(),
  }),
  strict({
    ...sceneInstructionCommon,
    kind: z.literal('wait-layout-signal'),
    owner: z.enum(['invocation', 'active-room', 'runtime-session']),
    signalId: layoutContractIdSchema,
    skippable: z.boolean(),
    slot: z.enum(['hud', 'dialogue-box', 'overlay', 'custom']),
  }),
  strict({
    ...sceneInstructionCommon,
    kind: z.literal('wait-composition-signal'),
    owner: z.enum(['invocation', 'active-room']),
    target: z.discriminatedUnion('kind', [
      strict({
        kind: z.literal('instance'),
        slotId: id,
        address: strict({
          compositionInstances: z.array(z.array(id).min(1).max(128)).max(16),
          terminal: z.array(id).min(1).max(128),
        }),
      }),
      strict({
        kind: z.literal('composition'),
        composition: strict({ kind: z.literal('composition'), id }),
      }),
    ]),
    signalId: z
      .string()
      .min(1)
      .regex(/^[^./~]+$/u),
    skippable: z.boolean(),
  }),
  strict({
    ...sceneInstructionCommon,
    kind: z.literal('wait-playback'),
    target: z.discriminatedUnion('kind', [
      strict({
        kind: z.literal('stage'),
        owner: z.enum(['invocation', 'active-room', 'runtime-session']),
        target: strict({
          slotId: id,
          address: strict({
            compositionInstances: z.array(z.array(id).min(1).max(128)).max(16),
            terminal: z.array(id).min(1).max(128),
          }),
        }),
      }),
      strict({
        kind: z.literal('video-event'),
        eventId: id,
      }),
    ]),
    wait: playbackWaitSchema,
    skippable: z.boolean().optional(),
  }),
  strict({
    ...sceneInstructionCommon,
    branches: z.array(strict({ condition: compiledConditionSchema, id, targetInstructionId: id })),
    fallbackInstructionId: id,
    kind: z.literal('conditional-branch'),
  }),
  strict({
    ...sceneInstructionCommon,
    autosaveSafePoint: z.boolean(),
    kind: z.literal('choice'),
    options: z
      .array(
        strict({
          condition: compiledConditionSchema.optional(),
          effects: z.array(compiledGameplayCommandSchema),
          id,
          label: compiledTextSchema,
          targetInstructionId: id,
          seenTracking: z.enum(['normal', 'never']).optional(),
          seenKey: z.string().min(1).optional(),
        }),
      )
      .min(1),
    prompt: compiledTextSchema.nullable(),
  }),
  strict({
    ...sceneInstructionCommon,
    action: z.enum(['show', 'hide', 'swap']),
    durationMs: z.number().int().nonnegative(),
    kind: z.literal('set-layout'),
    owner: z.enum(['invocation', 'active-room', 'runtime-session']),
    layout: layoutReferenceSchema.nullable(),
    scaleOverrides: layoutScaleOverridesSchema.optional(),
    skippable: z.boolean(),
    slot: z.enum(['hud', 'dialogue-box', 'overlay', 'custom']),
    duringModalActivity: z.enum(['hide', 'visible']).optional(),
    feeds: z
      .array(
        strict({
          port: z.string().min(1),
          mount: z.discriminatedUnion('owner', [
            strict({ owner: z.literal('invocation'), slotId: id }),
            strict({ owner: z.literal('active-room'), slotId: id }),
            strict({ owner: z.literal('runtime-session'), slotId: id }),
            strict({ owner: z.literal('continuous'), stage: typedReference('stage') }),
          ]),
          surface: id,
        }),
      )
      .optional(),
    transition: z.enum(['none', 'fade']),
    waitForCompletion: z.boolean(),
  }),
  strict({
    ...sceneInstructionCommon,
    kind: z.literal('mount-stage'),
    owner: z.enum(['invocation', 'active-room', 'runtime-session']),
    ...compiledStageMountShape,
  }),
  strict({
    ...sceneInstructionCommon,
    kind: z.literal('unmount-stage'),
    owner: z.enum(['invocation', 'active-room', 'runtime-session']),
    slotId: id,
  }),
  strict({
    ...sceneInstructionCommon,
    kind: z.literal('run-stage-activity'),
    stage: typedReference('stage'),
    bounds: normalizedRectSchema.optional(),
    inputs: z.record(
      z.string().min(1),
      z.union([
        strict({ literal: compiledCompositionSchemas.values.valueType }),
        strict({ globalProperty: propertyReferenceSchema }),
        strict({ sceneInput: id }),
      ]),
    ),
    outcomes: z.record(
      z.string().min(1),
      strict({
        targetInstructionId: id,
        payloadProperty: propertyReferenceSchema.optional(),
      }),
    ),
    onCancel: id.optional(),
    onFault: id.optional(),
    showHud: z.boolean().optional(),
  }),
  strict({
    ...sceneInstructionCommon,
    kind: z.literal('material-parameter'),
    owner: z.enum(['invocation', 'active-room', 'runtime-session']),
    target: compiledMaterialOccurrenceTargetSchema,
    material: materialReferenceSchema,
    parameter: z.string().min(1),
    value: compiledMaterialParameterValueSchema,
    transition: z.enum(['none', 'tween']),
    durationMs: z.number().int().nonnegative(),
    easing: z.enum(['linear', 'ease-in', 'ease-out', 'ease-in-out']),
    clock: z.enum(['gameplay', 'unscaled-presentation']),
    waitForCompletion: z.boolean(),
    skippable: z.boolean(),
  }),
  strict({
    ...sceneInstructionCommon,
    kind: z.literal('postprocess-effect'),
    owner: z.enum(['invocation', 'active-room', 'runtime-session']),
    action: z.enum(['upsert', 'remove']),
    instanceId: id,
    material: materialReferenceSchema.nullable(),
    materialParameters: z.array(compiledMaterialApplicationParameterOverrideSchema).optional(),
    materialTextures: z.array(compiledMaterialApplicationTextureOverrideSchema).optional(),
    scope: z.enum(['world', 'full-game-viewport']),
    order: z.number().int(),
    clock: z.enum(['gameplay', 'unscaled-presentation']),
  }),
  strict({
    ...sceneInstructionCommon,
    kind: z.literal('stage-playback'),
    owner: z.enum(['invocation', 'active-room', 'runtime-session']),
    target: strict({
      slotId: id,
      address: strict({
        compositionInstances: z.array(z.array(id).min(1).max(128)).max(16),
        terminal: z.array(id).min(1).max(128),
      }),
    }),
    command: stagePlaybackCommandSchema,
    wait: playbackWaitSchema.nullable().optional(),
  }),
  strict({
    ...sceneInstructionCommon,
    kind: z.literal('video-playback'),
    eventId: id,
    command: videoPlaybackCommandSchema,
    wait: playbackWaitSchema.nullable().optional(),
  }),
  strict({
    ...sceneInstructionCommon,
    kind: z.literal('model-playback'),
    owner: z.enum(['invocation', 'active-room', 'runtime-session']),
    target: strict({
      slotId: id,
      address: strict({
        compositionInstances: z.array(z.array(id).min(1).max(128)).max(16),
        terminal: z.array(id).min(1).max(128),
      }),
    }),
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
    clipAsset: assetReferenceSchema.optional(),
    loopMode: z.enum(['once', 'loop', 'ping-pong']).optional(),
    clock: z.enum(['gameplay', 'ambient']).optional(),
    rate: finiteNumber.positive().max(64).optional(),
    paused: z.boolean().optional(),
    replace: z.boolean().optional(),
    seconds: finiteNumber.optional(),
    node: z.union([z.string().min(1), z.number().int().min(0).max(1023)]).optional(),
    layer: z.number().int().min(0).max(7).optional(),
    mode: z.enum(['override', 'additive']).optional(),
    weight: z.number().finite().min(0).max(1).optional(),
    mask: z.array(z.string().min(1)).max(512).optional(),
    morphTarget: z.string().min(1).optional(),
    morphWeight: z.number().finite().min(-4).max(4).optional(),
    gaze: modelGazeSchema.optional(),
    ik: z.array(modelIkSchema).min(1).max(4).optional(),
    expression: z.string().min(1).optional(),
    expressionWeight: z.number().finite().min(0).max(1).optional(),
    fadeMs: z.number().int().min(0).max(10000).optional(),
    visible: z.boolean().optional(),
    transform: strict({
      position: z.tuple([finiteNumber, finiteNumber, finiteNumber]).optional(),
      rotationDeg: z.tuple([finiteNumber, finiteNumber, finiteNumber]).optional(),
      scale: z.tuple([finiteNumber, finiteNumber, finiteNumber]).optional(),
    }).optional(),
    additive: z.boolean().optional(),
  }).superRefine(validateModelPlaybackCommand),
  strict({
    ...sceneInstructionCommon,
    kind: z.literal('set-stage-light'),
    owner: z.enum(['invocation', 'active-room', 'runtime-session']),
    target: strict({
      slotId: id,
      address: strict({
        compositionInstances: z.array(z.array(id).min(1).max(128)).max(16),
        terminal: z.array(id).min(1).max(128),
      }),
    }),
    patch: spatialLightPatchSchema,
  }),
  strict({
    ...sceneInstructionCommon,
    kind: z.literal('set-stage-parameters'),
    owner: z.enum(['invocation', 'active-room', 'runtime-session']),
    target: strict({
      slotId: id,
      address: strict({
        compositionInstances: z.array(z.array(id).min(1).max(128)).max(16),
        terminal: z.array(id).min(1).max(128),
      }),
    }),
    patch: stageParameterPatchSchema,
  }),
  strict({
    ...sceneInstructionCommon,
    kind: z.literal('set-stage-audio-playing'),
    owner: z.enum(['invocation', 'active-room', 'runtime-session']),
    target: strict({
      slotId: id,
      address: strict({
        compositionInstances: z.array(z.array(id).min(1).max(128)).max(16),
        terminal: z.array(id).min(1).max(128),
      }),
    }),
    playing: z.boolean().nullable(),
  }),
  strict({
    ...sceneInstructionCommon,
    kind: z.literal('set-stage-audio-loop-range'),
    owner: z.enum(['invocation', 'active-room', 'runtime-session']),
    target: strict({
      slotId: id,
      address: strict({
        compositionInstances: z.array(z.array(id).min(1).max(128)).max(16),
        terminal: z.array(id).min(1).max(128),
      }),
    }),
    loopRange: audioLoopOverrideSchema.nullable(),
  }),
  strict({
    ...sceneInstructionCommon,
    kind: z.literal('inject-stage-impulse'),
    owner: z.enum(['invocation', 'active-room', 'runtime-session']),
    target: strict({
      slotId: id,
      address: strict({
        compositionInstances: z.array(z.array(id).min(1).max(128)).max(16),
        terminal: z.array(id).min(1).max(128),
      }),
    }),
    impulse: stageImpulseSchema,
  }),
  strict({
    ...sceneInstructionCommon,
    kind: z.literal('trigger-stage-audio'),
    owner: z.enum(['invocation', 'active-room', 'runtime-session']),
    target: strict({
      slotId: id,
      address: strict({
        compositionInstances: z.array(z.array(id).min(1).max(128)).max(16),
        terminal: z.array(id).min(1).max(128),
      }),
    }),
  }),
  strict({
    ...sceneInstructionCommon,
    kind: z.literal('set-particle-emitting'),
    owner: z.enum(['invocation', 'active-room', 'runtime-session']),
    target: strict({
      slotId: id,
      address: strict({
        compositionInstances: z.array(z.array(id).min(1).max(128)).max(16),
        terminal: z.array(id).min(1).max(128),
      }),
    }),
    emitting: z.boolean().nullable(),
  }),
  strict({
    ...sceneInstructionCommon,
    kind: z.literal('trigger-particle-burst'),
    owner: z.enum(['invocation', 'active-room', 'runtime-session']),
    target: strict({
      slotId: id,
      address: strict({
        compositionInstances: z.array(z.array(id).min(1).max(128)).max(16),
        terminal: z.array(id).min(1).max(128),
      }),
    }),
    count: z.number().int().min(1).max(65536),
  }),
  strict({
    ...sceneInstructionCommon,
    kind: z.literal('set-composition-inputs'),
    owner: z.enum(['invocation', 'active-room']),
    target: strict({
      slotId: id,
      address: strict({
        compositionInstances: z.array(z.array(id).min(1)).max(0),
        terminal: z.array(id).min(1).max(128),
      }),
    }),
    set: compiledCompositionSchemas.values,
    clear: z.array(z.string().min(1)),
    resetAll: z.boolean(),
    durationMs: z.number().int().nonnegative(),
    easing: z.enum(['linear', 'ease-in', 'ease-out', 'ease-in-out']),
    clock: z.enum(['gameplay', 'unscaled']),
    skippable: z.boolean(),
    await: z.boolean(),
  }),
  strict({
    ...sceneInstructionCommon,
    kind: z.literal('set-stage-transform'),
    ...compiledStageTransformChangeShape,
  }),
  strict({
    ...sceneInstructionCommon,
    kind: z.literal('set-camera-lens'),
    ...compiledCameraLensChangeShape,
  }),
  strict({
    ...sceneInstructionCommon,
    kind: z.literal('set-stage-camera'),
    ...compiledStageCameraSelectionShape,
  }),
  z.discriminatedUnion('mode', [
    strict({
      ...sceneInstructionCommon,
      kind: z.literal('stage-motion'),
      owner: z.enum(['invocation', 'active-room', 'runtime-session']),
      target: strict({
        slotId: id,
        address: strict({
          compositionInstances: z.array(z.array(id).min(1).max(128)).max(16),
          terminal: z.array(id).min(1).max(128),
        }),
      }),
      mode: z.literal('ambient'),
      action: z.enum(['set', 'disable', 'clear']),
      entry: id.nullable(),
      track: compiledStageMotionTrackSchema.nullable(),
      enabled: z.boolean(),
      playbackRate: finiteNumber.positive().max(64),
    }),
    strict({
      ...sceneInstructionCommon,
      kind: z.literal('stage-motion'),
      owner: z.enum(['invocation', 'active-room', 'runtime-session']),
      target: strict({
        slotId: id,
        address: strict({
          compositionInstances: z.array(z.array(id).min(1).max(128)).max(16),
          terminal: z.array(id).min(1).max(128),
        }),
      }),
      mode: z.literal('once'),
      track: compiledStageMotionTrackSchema,
      persistence: z.enum(['commit', 'transient']),
      await: z.boolean(),
      skippable: z.boolean(),
      clock: z.enum(['gameplay', 'unscaled']),
      playbackRate: finiteNumber.positive().max(64),
    }),
  ]),
  strict({
    ...sceneInstructionCommon,
    kind: z.literal('play-video'),
    owner: z.enum(['invocation', 'active-room', 'runtime-session']),
    video: assetReferenceSchema,
    audioSource: z.enum(['embedded', 'external']),
    audioAsset: assetReferenceSchema.optional(),
    volume: finiteNumber.min(0).max(1),
    muted: z.boolean(),
    backgroundAudioMix: z.enum(['pause', 'duck', 'continue']),
    waitForCompletion: z.boolean(),
    fit: z.enum(['fit', 'fill', 'stretch']),
    targetRect: strict({
      x: finiteNumber.min(0).max(1),
      y: finiteNumber.min(0).max(1),
      width: finiteNumber.positive().max(1),
      height: finiteNumber.positive().max(1),
    })
      .superRefine((rect, context) => {
        if (rect.x + rect.width > 1) {
          context.addIssue({
            code: 'custom',
            path: ['width'],
            message: 'Target rectangle exceeds horizontal screen bounds.',
          });
        }
        if (rect.y + rect.height > 1) {
          context.addIssue({
            code: 'custom',
            path: ['height'],
            message: 'Target rectangle exceeds vertical screen bounds.',
          });
        }
      })
      .nullable(),
    background: z
      .string()
      .regex(/^#(?:[0-9a-fA-F]{6}|[0-9a-fA-F]{8})$/)
      .nullable(),
    skipPolicy: z.enum(['always', 'after-viewed', 'never']),
    allowPlayerControls: z.boolean(),
    order: z.number().int().min(-2_147_483_648).max(2_147_483_647),
  }),
  strict({
    ...sceneInstructionCommon,
    children: z.array(transitionGroupChildSchema).min(1),
    color: z.string().nullable(),
    durationMs: z.number().int().nonnegative(),
    kind: z.literal('transition-group'),
    owner: z.enum(['invocation', 'active-room', 'runtime-session']),
    skippable: z.boolean(),
    transitionKind: z.enum(['fade', 'cut', 'dissolve']),
    waitForCompletion: z.boolean(),
  }),
]);
const sceneEventSchema = strict({
  blockRollback: z.boolean().optional(),
  id,
  timeline: strict({
    trackId: id,
    startMs: z.number().int().nonnegative(),
    durationMs: z.number().int().nonnegative(),
  }),
  completionDependencies: z.array(id),
  instruction: sceneInstructionSchema,
}).superRefine((event, context) => {
  if (
    event.instruction.kind === 'audio-cue' &&
    event.instruction.purpose !== 'voice' &&
    event.instruction.duck !== undefined
  )
    context.addIssue({
      code: 'custom',
      path: ['instruction', 'duck'],
      message: 'Ducking is only supported on Voice cues.',
    });
  if (event.instruction.kind === 'play-video') {
    if (event.instruction.audioSource === 'external' && event.instruction.audioAsset === undefined)
      context.addIssue({
        code: 'custom',
        path: ['instruction', 'audioAsset'],
        message: 'External cinematic audio requires an Audio Asset.',
      });
    if (event.instruction.audioSource === 'embedded' && event.instruction.audioAsset !== undefined)
      context.addIssue({
        code: 'custom',
        path: ['instruction', 'audioAsset'],
        message: 'Embedded cinematic audio cannot configure an external Audio Asset.',
      });
  }
  if (event.id !== event.instruction.id)
    context.addIssue({
      code: 'custom',
      path: ['instruction', 'id'],
      message: 'Scene Event and instruction IDs must match.',
    });
});
export const sceneProgramSchema = strict({ events: z.array(sceneEventSchema) });
const sceneStageSchema = z.discriminatedUnion('kind', [
  strict({ kind: z.literal('inherited') }),
  strict({ kind: z.literal('staged-room'), room: roomReferenceSchema }),
  strict({
    kind: z.literal('blank'),
    background: strict({
      asset: assetReferenceSchema.nullable(),
      color: z.string().nullable(),
      fit: z.enum(['cover', 'contain', 'stretch', 'center']),
      material: materialReferenceSchema.nullable(),
      materialParameters: z.array(compiledMaterialApplicationParameterOverrideSchema).optional(),
      materialTextures: z.array(compiledMaterialApplicationTextureOverrideSchema).optional(),
    }),
    layout: layoutReferenceSchema.nullable(),
  }),
]);
const compiledSceneInputDefinitionSchema = strict({
  defaultValue: runtimeValueSchema.optional(),
  id,
  label: z.string().min(1),
  nullable: z.boolean(),
  type: z.enum(['boolean', 'integer', 'number', 'string']),
});
const compiledSceneOutcomeDefinitionSchema = strict({ id, label: z.string().min(1) });
const compiledSceneTerminalSchema = z.discriminatedUnion('kind', [
  strict({ kind: z.literal('return'), outcome: id.nullable() }),
  strict({
    inputs: z.array(compiledSceneInputBindingSchema),
    kind: z.literal('continue-scene'),
    scene: sceneReferenceSchema,
  }),
  strict({ dialogue: dialogueReferenceSchema, kind: z.literal('continue-dialogue') }),
  strict({ kind: z.literal('release-to-exploration') }),
  strict({ kind: z.literal('complete-game') }),
]);
const sceneDefinitionSchema = strict({
  id,
  displayName: compiledTextSchema,
  stage: sceneStageSchema,
  inputs: z.array(compiledSceneInputDefinitionSchema),
  outcomes: z.array(compiledSceneOutcomeDefinitionSchema),
  program: sceneProgramSchema,
  terminal: compiledSceneTerminalSchema,
});

const dialogueCuePositionSchema = strict({
  start: z.number().int().nonnegative(),
  end: z.number().int().positive().optional(),
  order: z.number().int().nonnegative(),
});
const dialogueSemanticCueSchema = z.discriminatedUnion('kind', [
  strict({
    expressionId: id,
    id,
    kind: z.literal('speaker-expression'),
    weight: expressionWeightSchema,
    fadeInMs: z.number().int().min(1).max(10_000).optional(),
    fadeOutMs: z.number().int().min(1).max(10_000).optional(),
    easing: z.enum(['linear', 'ease-in', 'ease-out', 'ease-in-out']).optional(),
    position: dialogueCuePositionSchema,
  }),
  strict({
    id,
    kind: z.literal('stage'),
    position: dialogueCuePositionSchema,
    mutation: strict({
      action: z.enum(['update', 'show', 'hide', 'clear']),
      appearanceId: id.nullable().optional(),
      character: characterReferenceSchema.optional(),
      expressionId: id.optional(),
      offset: strict({ x: finiteNumber, y: finiteNumber }).optional(),
      poseId: id.optional(),
      position: z.enum(['left', 'center', 'right']).optional(),
      profileId: id.optional(),
      scale: finiteNumber.positive().optional(),
      weight: expressionWeightSchema,
      slotId: id,
    }),
  }),
  strict({
    id,
    kind: z.literal('media'),
    position: dialogueCuePositionSchema,
    mutation: strict({
      action: z.enum(['update', 'show', 'hide', 'clear']),
      content: z
        .discriminatedUnion('kind', [
          strict({ asset: assetReferenceSchema, kind: z.literal('image') }),
          strict({
            appearanceId: id.nullable(),
            character: characterReferenceSchema,
            expressionId: id,
            kind: z.literal('character'),
            weight: expressionWeightSchema,
            poseId: id,
            profileId: id,
          }),
        ])
        .optional(),
      slotId: id,
    }),
  }),
  strict({
    gestureId: id,
    id,
    kind: z.literal('gesture'),
    position: dialogueCuePositionSchema,
    slotId: id,
    waitForCompletion: z.boolean(),
    skippable: z.boolean(),
  }),
  strict({
    asset: assetReferenceSchema,
    gain: finiteNumber.min(0).max(1),
    id,
    kind: z.literal('voice'),
    spatialBinding: compiledAudioSpatialBindingSchema.optional(),
    startMs: audioStartMsSchema.optional(),
    duck: z.boolean().optional(),
    pan: finiteNumber.min(-1).max(1),
    pausePolicy: z.enum(['gameplay', 'owner', 'unscaled']),
    position: dialogueCuePositionSchema,
    skipBehavior: z.enum(['stop', 'suppress', 'play']),
    speechSync: z.boolean().optional(),
    waitForCompletion: z.boolean(),
  }).superRefine((value, context) =>
    validateAudioCueBinding({ ...value, purpose: value.kind }, context),
  ),
  strict({
    asset: assetReferenceSchema,
    causality: z.enum(['causal', 'disposable']),
    gain: finiteNumber.min(0).max(1),
    id,
    kind: z.literal('sound-effect'),
    spatialBinding: compiledAudioSpatialBindingSchema.optional(),
    pan: finiteNumber.min(-1).max(1),
    pausePolicy: z.enum(['gameplay', 'owner', 'unscaled']),
    position: dialogueCuePositionSchema,
    skipBehavior: z.enum(['stop', 'suppress', 'play']),
    synchronized: z.boolean(),
    waitForCompletion: z.boolean(),
  }).superRefine((value, context) =>
    validateAudioCueBinding({ ...value, purpose: value.kind }, context),
  ),
  audioFilterMutationSchemaFor(
    {
      id,
      kind: z.literal('audio-filter'),
      position: dialogueCuePositionSchema,
    },
    compiledAudioFilterTargetSchema,
    true,
  ),
  strict({
    id,
    kind: z.literal('set-stage-transform'),
    position: dialogueCuePositionSchema,
    ...compiledStageTransformChangeShape,
  }),
  strict({
    id,
    kind: z.literal('set-camera-lens'),
    position: dialogueCuePositionSchema,
    ...compiledCameraLensChangeShape,
  }),
  strict({
    id,
    kind: z.literal('set-stage-camera'),
    position: dialogueCuePositionSchema,
    ...compiledStageCameraSelectionShape,
  }),
  strict({
    id,
    kind: z.literal('model-playback'),
    position: dialogueCuePositionSchema,
    owner: z.enum(['invocation', 'active-room', 'runtime-session']),
    target: strict({
      slotId: id,
      address: strict({
        compositionInstances: z.array(z.array(id).min(1).max(128)).max(16),
        terminal: z.array(id).min(1).max(128),
      }),
    }),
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
    clipAsset: assetReferenceSchema.optional(),
    loopMode: z.enum(['once', 'loop', 'ping-pong']).optional(),
    clock: z.enum(['gameplay', 'ambient']).optional(),
    rate: finiteNumber.positive().max(64).optional(),
    paused: z.boolean().optional(),
    replace: z.boolean().optional(),
    seconds: finiteNumber.optional(),
    node: z.union([z.string().min(1), z.number().int().min(0).max(1023)]).optional(),
    layer: z.number().int().min(0).max(7).optional(),
    mode: z.enum(['override', 'additive']).optional(),
    weight: z.number().finite().min(0).max(1).optional(),
    mask: z.array(z.string().min(1)).max(512).optional(),
    morphTarget: z.string().min(1).optional(),
    morphWeight: z.number().finite().min(-4).max(4).optional(),
    gaze: modelGazeSchema.optional(),
    ik: z.array(modelIkSchema).min(1).max(4).optional(),
    expression: z.string().min(1).optional(),
    expressionWeight: z.number().finite().min(0).max(1).optional(),
    fadeMs: z.number().int().min(0).max(10000).optional(),
    visible: z.boolean().optional(),
    transform: strict({
      position: z.tuple([finiteNumber, finiteNumber, finiteNumber]).optional(),
      rotationDeg: z.tuple([finiteNumber, finiteNumber, finiteNumber]).optional(),
      scale: z.tuple([finiteNumber, finiteNumber, finiteNumber]).optional(),
    }).optional(),
    additive: z.boolean().optional(),
  }).superRefine(validateModelPlaybackCommand),
  strict({
    emphasis: z.discriminatedUnion('kind', [
      strict({
        amplitude: strict({ x: finiteNumber, y: finiteNumber }),
        durationMs: z.number().int().positive(),
        frequencyHz: finiteNumber.positive(),
        kind: z.literal('shake'),
        skippable: z.boolean(),
        waitForCompletion: z.boolean(),
      }),
      strict({
        durationMs: z.number().int().positive(),
        kind: z.literal('punch'),
        rotationDegrees: finiteNumber,
        skippable: z.boolean(),
        translation: strict({ x: finiteNumber, y: finiteNumber }),
        waitForCompletion: z.boolean(),
        zoomDelta: finiteNumber,
      }),
      strict({
        color: z.string().min(1),
        durationMs: z.number().int().positive(),
        kind: z.literal('flash'),
        opacity: finiteNumber.min(0).max(1),
        skippable: z.boolean(),
        waitForCompletion: z.boolean(),
      }),
    ]),
    id,
    kind: z.literal('camera'),
    position: dialogueCuePositionSchema,
  }),
]);

const dialogueWindowFields = {
  presentationMode: z.string().min(1).optional(),
  windowPolicy: z.enum(['replace', 'append']).optional(),
  meta: z
    .record(
      z.string().min(1),
      z.lazy(() => compiledLayoutPersistableValueSchema),
    )
    .optional(),
};
const dialogueSeenFields = {
  seenTracking: z.enum(['normal', 'never']).optional(),
  seenKey: z.string().min(1).optional(),
};
const interruptContinuationsSchema = z
  .enum(['preserve', 'discard-current', 'discard-all'])
  .optional();
const dialogueInterruptRouteSchema = strict({
  id,
  condition: compiledConditionSchema.optional(),
  effects: z.array(compiledGameplayCommandSchema),
  dismissSource: z.boolean().optional(),
  canReturn: z.boolean().optional(),
  target: z.discriminatedUnion('kind', [
    strict({ kind: z.literal('block'), blockId: id }),
    strict({
      kind: z.literal('handoff'),
      resumeBlockId: id,
      payload: compiledGameplayValueSchema.optional(),
    }),
  ]),
});
const dialogueInterruptOverridesSchema = z
  .array(
    strict({
      interruptId: id,
      disabled: z.boolean().optional(),
      routes: z.array(dialogueInterruptRouteSchema).optional(),
    }),
  )
  .optional();
const dialogueSegmentSchema = z.discriminatedUnion('kind', [
  strict({
    ...dialogueWindowFields,
    ...dialogueSeenFields,
    interrupts: dialogueInterruptOverridesSchema,
    blockRollback: z.boolean().optional(),
    clearWindow: z.boolean().optional(),
    autosaveSafePoint: z.boolean(),
    condition: compiledConditionSchema.optional(),
    cues: z.array(dialogueSemanticCueSchema),
    effects: z.array(compiledGameplayCommandSchema),
    id,
    kind: z.literal('line'),
    logged: z.boolean(),
    showOnce: z.boolean(),
    speaker: characterReferenceSchema.nullable(),
    text: compiledTextSchema,
  }),
  strict({
    condition: compiledConditionSchema.optional(),
    id,
    kind: z.literal('run-lua'),
    mayYield: z.boolean(),
    source: z.string().min(1),
  }),
  strict({
    condition: compiledConditionSchema.optional(),
    id,
    inputs: z.array(compiledSceneInputBindingSchema),
    kind: z.literal('call-scene'),
    scene: sceneReferenceSchema,
    uiPolicy: z.enum(['preserve', 'conceal']),
  }),
  strict({
    condition: compiledConditionSchema.optional(),
    id,
    kind: z.literal('handoff'),
    payload: runtimeValueSchema.optional(),
  }),
  strict({
    condition: compiledConditionSchema.optional(),
    id,
    kind: z.literal('clear-window'),
  }),
  strict({
    condition: compiledConditionSchema.optional(),
    id,
    kind: z.literal('return-from-interrupt'),
    position: z.enum(['current-line', 'next-line']),
  }),
]);
const dialogueBlockSchema = z.discriminatedUnion('kind', [
  strict({
    ...dialogueWindowFields,
    defaultSpeaker: characterReferenceSchema.nullable(),
    id,
    kind: z.literal('sequence'),
    segments: z.array(dialogueSegmentSchema),
    interrupts: dialogueInterruptOverridesSchema,
    statementNavigation: strict({ wrap: z.boolean().optional() }).optional(),
    manualAdvance: z.boolean().optional(),
  }),
  strict({ ...dialogueWindowFields, id, kind: z.literal('choice') }),
  strict({
    id,
    interruptContinuations: interruptContinuationsSchema,
    kind: z.literal('redirect'),
    targetBlockId: id,
  }),
]);
const dialogueEdgeSchema = z.discriminatedUnion('kind', [
  strict({
    fromBlockId: id,
    id,
    interruptContinuations: interruptContinuationsSchema,
    kind: z.literal('next'),
    toBlockId: id,
  }),
  strict({
    ...dialogueSeenFields,
    autosaveSafePoint: z.boolean(),
    condition: compiledConditionSchema.optional(),
    effects: z.array(compiledGameplayCommandSchema),
    fromBlockId: id,
    id,
    interruptContinuations: interruptContinuationsSchema,
    kind: z.literal('choice'),
    label: compiledTextSchema,
    logged: z.boolean(),
    toBlockId: id,
  }),
]);
export const dialogueProgramSchema = strict({
  blocks: z.array(dialogueBlockSchema),
  edges: z.array(dialogueEdgeSchema),
  entryBlockId: id,
});
const dialogueInterruptSchema = strict({
  id,
  label: compiledTextSchema.optional(),
  icon: assetReferenceSchema.optional(),
  hideFromBuiltIn: z.boolean().optional(),
  payload: z.array(
    strict({
      id: layoutContractIdSchema,
      type: z.enum(['boolean', 'integer', 'number', 'string', 'interactable-instance']),
    }),
  ),
  sources: z.array(
    z.discriminatedUnion('kind', [
      strict({ kind: z.literal('input-action'), action: layoutContractIdSchema }),
      strict({ kind: z.literal('dialogue-control') }),
      strict({
        kind: z.literal('layout-signal'),
        layout: layoutReferenceSchema,
        signalId: layoutContractIdSchema,
      }),
    ]),
  ),
  routes: z.array(dialogueInterruptRouteSchema),
});
const dialogueDefinitionSchema = strict({
  interrupts: z.array(dialogueInterruptSchema).optional(),
  manualAdvance: z.boolean().optional(),
  ...dialogueWindowFields,
  layout: layoutReferenceSchema.nullable().optional(),
  includeChoicesInWindow: z.boolean().optional(),
  maxWindowEntries: z.number().int().min(1).max(100000).optional(),
  id,
  completion: compiledFlowTargetSchema,
  defaultSpeaker: characterReferenceSchema.nullable(),
  displayName: compiledTextSchema,
  stageSlots: z.array(
    strict({
      id,
      initial: strict({
        appearanceId: id.nullable(),
        character: characterReferenceSchema,
        expressionId: id,
        offset: strict({ x: finiteNumber, y: finiteNumber }),
        poseId: id,
        position: z.enum(['left', 'center', 'right']),
        profileId: id,
        scale: finiteNumber.positive(),
        weight: expressionWeightSchema,
        visible: z.boolean(),
      }).nullable(),
      speakerSync: z.boolean(),
    }),
  ),
  mediaSlots: z.array(
    strict({
      id,
      initial: z
        .discriminatedUnion('kind', [
          strict({ asset: assetReferenceSchema, kind: z.literal('image') }),
          strict({
            appearanceId: id.nullable(),
            character: characterReferenceSchema,
            expressionId: id,
            kind: z.literal('character'),
            weight: expressionWeightSchema,
            poseId: id,
            profileId: id,
          }),
        ])
        .nullable(),
      visible: z.boolean(),
    }),
  ),
  program: dialogueProgramSchema,
  settings: strict({
    logMode: z.enum(['everything', 'nothing', 'only-choices', 'only-lines']),
    showDisabledChoices: z.boolean(),
  }),
});

const normalizedMapCoordinate = finiteNumber.min(0).max(1);
const mapPointSchema = strict({ x: normalizedMapCoordinate, y: normalizedMapCoordinate });
const mapPolygonSchema = strict({ points: z.array(mapPointSchema).min(3) });
const mapExitReferenceSchema = strict({ exitId: id, room: roomReferenceSchema });
const mapLocationSchema = strict({
  id,
  room: roomReferenceSchema,
  regions: z.array(mapPolygonSchema),
  label: compiledTextSchema.nullable(),
  icon: assetReferenceSchema.nullable(),
  style: z.string().min(1).nullable(),
  labelAnchor: mapPointSchema.nullable(),
  connectionAnchor: mapPointSchema.nullable(),
  visibility: compiledConditionSchema,
  pickOrder: z.number().int(),
  logicalOrder: z.number().int(),
});
const mapDefinitionSchema = strict({
  id,
  connections: z.array(
    strict({
      id,
      exits: z.array(mapExitReferenceSchema).min(1).max(2),
      sourceLocationId: id,
      targetLocationId: id,
      label: compiledTextSchema.nullable(),
      icon: assetReferenceSchema.nullable(),
      style: z.string().min(1).nullable(),
      visibility: compiledConditionSchema,
      logicalOrder: z.number().int(),
      path: z.array(mapPointSchema),
      hitRegions: z.array(mapPolygonSchema),
    }),
  ),
  locations: z.array(mapLocationSchema),
  presentation: strict({
    background: assetReferenceSchema.nullable(),
    initialMode: z.enum(['minimap', 'full-map']),
    layout: layoutReferenceSchema.nullable(),
    title: compiledTextSchema.nullable(),
  }),
});

const localizedAssetRealizationSchema = z.discriminatedUnion('state', [
  strict({ locale: z.string().min(1), state: z.literal('source') }),
  strict({ locale: z.string().min(1), state: z.literal('variant'), asset: assetReferenceSchema }),
]);
export const assetResourceSchema = z
  .discriminatedUnion('kind', [
    strict({
      aliases: z.array(z.string().min(1)),
      id,
      kind: z.literal('image'),
      path: z.string().min(1),
      sampling: z.enum(imageSamplingValues),
      width: z.number().int().positive(),
      height: z.number().int().positive(),
      localized: z.array(localizedAssetRealizationSchema).optional(),
    }),
    strict({
      aliases: z.array(z.string().min(1)),
      id,
      kind: z.enum(['font', 'text', 'data', 'binary']),
      path: z.string().min(1),
      localized: z.array(localizedAssetRealizationSchema).optional(),
    }),
    strict({
      aliases: z.array(z.string().min(1)),
      id,
      kind: z.literal('video'),
      path: z.string().min(1),
      localized: z.array(localizedAssetRealizationSchema).optional(),
      cinematic: z.boolean().optional(),
      directVideo: z.boolean().optional(),
      stageVideoAudio: z.boolean().optional(),
      subtitles: z
        .array(strict({ locale: z.string().min(1), asset: assetReferenceSchema }))
        .optional(),
      markers: z.array(animationMarkerSchema).optional(),
      markerOverrides: z
        .array(strict({ locale: z.string().min(1), markers: z.array(animationMarkerSchema) }))
        .optional(),
    }),
    strict({
      aliases: z.array(z.string().min(1)),
      id,
      kind: z.literal('model'),
      path: z.string().min(1),
      localized: z.array(localizedAssetRealizationSchema).optional(),
      modelSpawn: z.lazy(() => modelSpawnCatalogSchema).optional(),
      modelVrm: strict({ animationOnly: z.boolean(), hasBoneTracks: z.boolean() }).optional(),
    }),
    strict({
      aliases: z.array(z.string().min(1)),
      id,
      kind: z.literal('audio'),
      path: z.string().min(1),
      localized: z.array(localizedAssetRealizationSchema).optional(),
      audioLoop: audioLoopRangeSchema.refine((range) => range.startMs < range.endMs).optional(),
      speechTiming: z.boolean().optional(),
    }),
  ])
  .refine(
    (asset) =>
      asset.kind === 'model'
        ? asset.path === 'assets/.prepared-models/' + asset.id + '/model.ntpm'
        : !asset.path.startsWith('assets/.prepared-models/'),
    'Invalid prepared Model resource path.',
  );
const animationResourceSchema = strict({
  id,
  canvas: strict({
    width: z.number().int().positive().max(MAX_REFERENCE_RESOLUTION_DIMENSION),
    height: z.number().int().positive().max(MAX_REFERENCE_RESOLUTION_DIMENSION),
  }),
  defaultMotionId: id,
  motions: z.array(
    z.discriminatedUnion('kind', [
      strict({
        id,
        kind: z.literal('sprite-sequence'),
        markers: z.array(animationMarkerSchema),
        frames: z
          .array(
            strict({
              image: assetReferenceSchema,
              durationMs: z.number().int().positive(),
            }),
          )
          .min(1),
      }),
      strict({
        id,
        kind: z.literal('video'),
        markers: z.array(animationMarkerSchema),
        video: assetReferenceSchema,
        sourceRange: strict({
          startMs: z.number().int().nonnegative(),
          endMs: z.number().int().positive(),
        }).optional(),
        frameSampling: z
          .discriminatedUnion('mode', [
            strict({ mode: z.literal('source') }),
            strict({
              mode: z.literal('target-fps'),
              fps: strict({
                numerator: z.number().int().positive().safe(),
                denominator: z.number().int().positive().safe(),
              }),
            }),
            strict({
              mode: z.literal('retain-percent'),
              percent: z.number().int().min(1).max(100),
            }),
          ])
          .optional(),
      }),
    ]),
  ),
});
const layoutSourceSchema = z.discriminatedUnion('kind', [
  strict({ kind: z.literal('inline'), text: z.string() }),
  strict({ asset: assetReferenceSchema, kind: z.literal('asset') }),
]);
const layoutLuaSourceSchema = strict({ kind: z.literal('inline'), text: z.string() });
const layoutContractValueTypeSchema = z.enum(['boolean', 'integer', 'number', 'string']);
const layoutContractValueShapeSchema = strict({
  nullable: z.boolean(),
  type: layoutContractValueTypeSchema,
});
const compiledLayoutPersistableValueSchema: z.ZodType<unknown> = z.lazy(() =>
  z.union([
    z.null(),
    z.boolean(),
    z.number().finite(),
    z.string(),
    z.array(compiledLayoutPersistableValueSchema),
    z.record(z.string().min(1), compiledLayoutPersistableValueSchema),
  ]),
);
const compiledLayoutStateShapeSchema: z.ZodType<unknown> = z.lazy(() =>
  z.discriminatedUnion('type', [
    strict({
      defaultValue: compiledLayoutPersistableValueSchema.nullable(),
      hasDefault: z.boolean(),
      nullable: z.boolean(),
      type: layoutContractValueTypeSchema,
    }),
    strict({
      defaultValue: compiledLayoutPersistableValueSchema.nullable(),
      hasDefault: z.boolean(),
      items: compiledLayoutStateShapeSchema,
      nullable: z.boolean(),
      type: z.literal('array'),
    }),
    strict({
      defaultValue: compiledLayoutPersistableValueSchema.nullable(),
      fields: z.array(
        strict({
          id: layoutContractIdSchema,
          required: z.boolean(),
          shape: compiledLayoutStateShapeSchema,
        }),
      ),
      hasDefault: z.boolean(),
      nullable: z.boolean(),
      type: z.literal('object'),
    }),
  ]),
);
const compiledLayoutHudShapeTypeSchema = z.enum(['boolean', 'integer', 'number', 'string', 'any']);
const compiledLayoutHudShapeSchema: z.ZodType<unknown> = z.lazy(() =>
  z.discriminatedUnion('type', [
    strict({
      defaultValue: compiledLayoutPersistableValueSchema.nullable(),
      hasDefault: z.boolean(),
      nullable: z.boolean(),
      type: compiledLayoutHudShapeTypeSchema,
    }),
    strict({
      defaultValue: compiledLayoutPersistableValueSchema.nullable(),
      hasDefault: z.boolean(),
      items: compiledLayoutHudShapeSchema,
      nullable: z.boolean(),
      type: z.literal('array'),
    }),
    strict({
      defaultValue: compiledLayoutPersistableValueSchema.nullable(),
      fields: z.array(
        strict({
          id: layoutContractIdSchema,
          required: z.boolean(),
          shape: compiledLayoutHudShapeSchema,
        }),
      ),
      hasDefault: z.boolean(),
      nullable: z.boolean(),
      type: z.literal('object'),
    }),
  ]),
);
const compiledLayoutHudContractSchema = strict({
  events: z.array(
    strict({
      fields: z.array(
        strict({
          id: layoutContractIdSchema,
          required: z.boolean(),
          shape: compiledLayoutHudShapeSchema,
        }),
      ),
      id: layoutContractIdSchema,
    }),
  ),
  fields: z.array(
    strict({
      id: layoutContractIdSchema,
      shape: compiledLayoutHudShapeSchema,
    }),
  ),
});
const layoutResourceSchema = strict({
  contract: strict({
    feeds: z.array(strict({ forwardInput: z.boolean(), id: layoutContractIdSchema })),
    hud: compiledLayoutHudContractSchema.nullable(),
    inputs: z.array(
      strict({
        defaultValue: runtimeValueSchema.nullable(),
        hasDefault: z.boolean(),
        id: layoutContractIdSchema,
        nullable: z.boolean(),
        type: layoutContractValueTypeSchema,
      }),
    ),
    signals: z.array(
      strict({
        fields: z.array(
          strict({
            id: layoutContractIdSchema,
            required: z.boolean(),
            ...layoutContractValueShapeSchema.shape,
          }),
        ),
        id: layoutContractIdSchema,
      }),
    ),
    state: compiledLayoutStateShapeSchema.nullable(),
  }).optional(),
  dependencies: strict({
    fonts: z.array(assetReferenceSchema),
    images: z.array(assetReferenceSchema),
    materials: z.array(
      strict({
        material: materialReferenceSchema,
        materialParameters: z.array(compiledMaterialApplicationParameterOverrideSchema).optional(),
        materialTextures: z.array(compiledMaterialApplicationTextureOverrideSchema).optional(),
      }),
    ),
    scripts: z.array(
      z
        .string()
        .regex(/^project:\/scripts\/(?!.*(?:^|\/)\.\.(?:\/|$))(?!.*\\)(?!.*\/\/)[^/].*\.lua$/u),
    ),
    stylesheets: z.array(assetReferenceSchema),
    data: z.array(assetReferenceSchema),
  }),
  id,
  kind: z.enum(['document', 'fragment']),
  lua: layoutLuaSourceSchema,
  mount: strict({ defaultParent: z.string().nullable(), scopedStyles: z.boolean() }),
  rcss: layoutSourceSchema,
  rml: layoutSourceSchema,
  script: strict({ enabled: z.boolean(), namespace: z.string().nullable() }),
  scalePolicy: layoutScalePolicySchema,
  target: z.enum([
    'default-ui',
    'dialogue-ui',
    'scene-overlay',
    'room-overlay',
    'menu-ui',
    'custom-overlay',
  ]),
});
const safeProjectLogicalPath = z
  .string()
  .regex(/^project:\/(?!.*(?:^|\/)\.\.(?:\/|$))(?!.*\\)(?!.*\/\/)[^/].+$/);
const scriptResourceSchema = strict({
  id,
  source: z.discriminatedUnion('kind', [
    strict({ kind: z.literal('inline-lua'), source: z.string() }),
    strict({ kind: z.literal('project-file'), path: safeProjectLogicalPath }),
  ]),
});

const compiledMessageArgumentTypeSchema = z.enum([
  'printable',
  'string',
  'number',
  'integer',
  'plural-number',
]);
const compiledMessagePatternNodeSchema = z.discriminatedUnion('kind', [
  strict({ kind: z.literal('text'), text: z.string() }),
  strict({
    kind: z.literal('plural'),
    argument: z.string().regex(/^[A-Za-z_][A-Za-z0-9_-]*$/u),
    cases: z.array(strict({ key: z.string(), node: z.number().int().nonnegative() })).min(1),
  }),
  strict({
    kind: z.literal('select'),
    argument: z.string().regex(/^[A-Za-z_][A-Za-z0-9_-]*$/u),
    cases: z.array(strict({ key: z.string(), node: z.number().int().nonnegative() })).min(1),
  }),
]);
const compiledMessagePatternSchema = strict({
  root: z.number().int().nonnegative(),
  nodes: z.array(compiledMessagePatternNodeSchema).min(1),
});
const localizationCatalogSchema = strict({
  entries: z.array(
    strict({
      messageId: z.number().int().nonnegative(),
      value: z.string(),
      pattern: compiledMessagePatternSchema.optional(),
      dialogueCues: z
        .array(
          strict({
            id: z.string().min(1),
            position: strict({
              start: z.number().int().nonnegative(),
              end: z.number().int().positive().optional(),
              order: z.number().int().nonnegative(),
            }),
          }),
        )
        .optional(),
      arguments: z
        .array(
          strict({
            name: z.string().regex(/^[A-Za-z_][A-Za-z0-9_-]*$/u),
            type: compiledMessageArgumentTypeSchema,
          }),
        )
        .min(1)
        .optional(),
    }),
  ),
  locale: z.string().check(z.trim(), z.minLength(1)),
});
const compiledPluralRelationSchema = strict({
  operand: z.enum(['n', 'i', 'v', 'w', 'f', 't', 'e']),
  modulo: z.number().int().positive().nullable(),
  negated: z.boolean(),
  ranges: z
    .array(strict({ minimum: finiteNumber.nonnegative(), maximum: finiteNumber.nonnegative() }))
    .min(1),
});
const compiledLocaleSchema = strict({
  locale: z.string().check(z.trim(), z.minLength(1)),
  parentLocale: z.string().check(z.trim(), z.minLength(1)).nullable(),
  supported: z.boolean(),
  nativeName: z.string().min(1),
  displayName: z.string().min(1),
  rightToLeft: z.boolean(),
  fontStack: z.array(entityIdSchema),
  pluralCategories: z.array(z.enum(['zero', 'one', 'two', 'few', 'many', 'other'])).min(1),
  pluralRules: z.array(
    strict({
      category: z.enum(['zero', 'one', 'two', 'few', 'many']),
      alternatives: z.array(z.array(compiledPluralRelationSchema).min(1)).min(1),
    }),
  ),
  numberFormat: strict({
    decimalSeparator: z.string().min(1),
    groupSeparator: z.string(),
    primaryGroupSize: z.number().int().nonnegative().max(9),
    secondaryGroupSize: z.number().int().nonnegative().max(9),
    digits: z.array(z.string().min(1)).length(10),
  }),
  catalogPath: z.string().min(1).optional(),
});
const cursorHotspotTargetSchema = z.union([
  cursorTargetSchema,
  strict({ kind: z.literal('inherit'), semantic: z.literal('pointer') }),
]);

const runtimeSettingsSchema = strict({
  dialogueLineMetaShape: compiledLayoutStateShapeSchema.optional(),
  rollback: strict({
    enabled: z.boolean().optional(),
    maxSteps: z.number().int().positive().max(1000).optional(),
    memoryBudgetBytes: z
      .number()
      .int()
      .positive()
      .max(256 * 1024 * 1024)
      .optional(),
    allowAcrossChoices: z.boolean().optional(),
    allowAcrossRoomTransitions: z.boolean().optional(),
    allowAcrossStageActivities: z.boolean().optional(),
  }).optional(),
  display: strict({
    referenceResolution: strict({
      height: z.number().int().positive().max(MAX_REFERENCE_RESOLUTION_DIMENSION),
      width: z.number().int().positive().max(MAX_REFERENCE_RESOLUTION_DIMENSION),
    }),
    barColor: z.string(),
    worldRasterPolicy: z.enum(['capped', 'native']),
  }),
  accessibility: strict({
    uiScale: strict({
      enabled: z.boolean(),
      maximum: positiveFiniteNumber,
      minimum: positiveFiniteNumber,
    }),
    textScale: strict({
      enabled: z.boolean(),
      maximum: positiveFiniteNumber,
      minimum: positiveFiniteNumber,
    }),
  }),
  cursors: strict({
    defaults: strict({
      default: cursorTargetSchema,
      pointer: cursorTargetSchema,
      hotspot: cursorHotspotTargetSchema,
    }),
    named: z.array(
      strict({
        id,
        image: assetReferenceSchema,
        hotspotX: z.number().int().nonnegative(),
        hotspotY: z.number().int().nonnegative(),
      }),
    ),
  }),
  audio: strict({
    purposes: strict({
      music: strict({ volume: finiteNumber.min(0).max(1), muted: z.boolean() }),
      ambience: strict({ volume: finiteNumber.min(0).max(1), muted: z.boolean() }),
      voice: strict({ volume: finiteNumber.min(0).max(1), muted: z.boolean() }),
      'sound-effect': strict({ volume: finiteNumber.min(0).max(1), muted: z.boolean() }),
      'ui-sound': strict({ volume: finiteNumber.min(0).max(1), muted: z.boolean() }),
    }),
    voiceDucking: strict({
      enabled: z.boolean(),
      musicGain: finiteNumber.min(0).max(1),
      ambienceGain: finiteNumber.min(0).max(1),
      attackMs: z.number().int().min(0).max(5000).optional(),
      releaseMs: z.number().int().min(0).max(10000).optional(),
      holdMs: z.number().int().min(0).max(5000).optional(),
    }),
  }),
  inventory: strict({
    playerInventory: id.nullable(),
    defaultLayout: layoutReferenceSchema.nullable(),
  }),
  interaction: strict({
    defaultVerbMenuLayout: layoutReferenceSchema.nullable(),
  }),
  systemLayouts: z.array(
    strict({
      layout: layoutReferenceSchema.nullable(),
      role: z.enum([
        'title',
        'game-hud',
        'pause-menu',
        'save-menu',
        'load-menu',
        'settings-menu',
        'text-log',
        'modal',
        'debug-overlay',
        'command-builder',
        'scene-text',
        'scene-choice',
        'dialogue',
        'licenses',
      ]),
    }),
  ),
  roomNavigationTransition: roomNavigationTransitionSchema,
  titleScreen: strict({
    showAuthor: z.boolean(),
    showProjectTitle: z.boolean(),
    startLabel: compiledTextSchema,
    subtitle: compiledTextSchema,
    titleImage: assetReferenceSchema.nullable(),
  }),
});

export const compiledDiagnosticSchema = strict({
  code: z.string().min(1),
  jsonPointer: z.string(),
  message: z.string(),
  severity: z.enum(['error', 'warning', 'info']),
  sourcePath: z.string(),
  sortKey: strict({ code: z.string(), jsonPointer: z.string(), sourcePath: z.string() }),
});

const spatialMaterialApplicationSchema = strict({
  material: materialReferenceSchema,
  parameters: z.array(compiledMaterialApplicationParameterOverrideSchema),
  textures: z.array(compiledMaterialApplicationTextureOverrideSchema),
});
const stageNodeMaterialApplicationSchema = spatialMaterialApplicationSchema.extend({
  textures: z.array(
    z.union([
      compiledMaterialApplicationTextureOverrideSchema,
      strict({ name: z.string().min(1), ...simulationTextureOverrideShape }),
    ]),
  ),
});
const compiledTypographySchema = authoringTypographySchema.extend({
  fontFamilies: z.record(
    id,
    fontFamilySchema.extend({
      regular: assetReferenceSchema,
      bold: assetReferenceSchema.optional(),
      italic: assetReferenceSchema.optional(),
      boldItalic: assetReferenceSchema.optional(),
      syntheticStyles: z.boolean(),
    }),
  ),
  styles: z.record(
    id,
    textStyleSchema.extend({
      material: spatialMaterialApplicationSchema.optional(),
      speechBlip: speechBlipConfigSchema.extend({ asset: assetReferenceSchema }).optional(),
    }),
  ),
  fallbackFontStack: z.array(id),
});
const spatialRectSchema = strict({
  x: finiteNumber,
  y: finiteNumber,
  width: positiveFiniteNumber,
  height: positiveFiniteNumber,
});
const spatialInputRegionSchema = strict({
  modelNode: z.string().min(1).optional(),
  shape: z.enum(['bounds', 'rect', 'box', 'polygon', 'normalized-rect']),
  rect: spatialRectSchema.optional(),
  polygon: z
    .array(z.tuple([finiteNumber.min(0).max(1), finiteNumber.min(0).max(1)]))
    .min(3)
    .max(128)
    .optional(),
  hitTolerance: finiteNumber.min(0).max(64).optional(),
  inputOrder: z.number().int().min(-2147483648).max(2147483647).optional(),
  minimum: spatialVec3Schema.optional(),
  maximum: spatialVec3Schema.optional(),
  alphaMask: assetReferenceSchema.optional(),
  alphaThreshold: finiteNumber.min(0).max(1).optional(),
  maskMode: z.enum(['alpha', 'alpha-or-luminance', 'indexed']).optional(),
  maskIndex: z.number().int().min(1).max(255).optional(),
  highlight: hotspotHighlightSchema.optional(),
  cursor: cursorTargetSchema.optional(),
  sampleVisualAlpha: z.boolean().optional(),
  signal: compiledCompositionSchemas.emission.optional(),
  target: z
    .discriminatedUnion('kind', [
      strict({ kind: z.literal('feature'), room: roomReferenceSchema, feature: id }),
      strict({ kind: z.literal('exit'), room: roomReferenceSchema, exit: id }),
    ])
    .optional(),
});
const modelMorphChannelSchema = strict({
  node: modelIndex.max(1023),
  target: modelIndex.max(63),
});
const modelClipDefinitionSchema = strict({
  duration: finiteNumber.positive(),
  channels: z
    .array(
      strict({
        node: modelIndex.max(1023),
        property: z.enum(['translation', 'rotation', 'scale']),
      }),
    )
    .max(3072),
  morphChannels: z.array(modelMorphChannelSchema).max(65536).optional(),
  expressionChannels: z.array(z.string().min(1)).min(1).max(1024).optional(),
  lookAt: z.literal(true).optional(),
});
const modelPlaybackCatalogSchema = strict({
  nodeCount: modelIndex.min(1).max(1024),
  writableNodes: z.array(modelIndex.max(1023)).max(512),
  nodeParents: z.array(modelIndex.max(1023).nullable()).max(1024).optional(),
  blockedTrackingNodes: z.array(modelIndex.max(1023)).min(1).max(1024).optional(),
  morphChannels: z.array(modelMorphChannelSchema).max(32768).optional(),
  morphKeys: z
    .record(z.string().min(1), z.array(modelMorphChannelSchema).min(1).max(32768))
    .optional(),
  clips: z.array(modelClipDefinitionSchema).max(128),
  externalClips: z.record(id, z.array(modelClipDefinitionSchema).min(1).max(128)).optional(),
  externalClipKeys: z.record(id, z.record(z.string().min(1), modelIndex.max(127))).optional(),
  externalClipDependencies: z.array(id).min(1).optional(),
  vrmExpressionKeys: z.array(z.string().min(1)).max(1024).optional(),
});
const modelInitialClipWireSchema = strict({
  clip: modelIndex.max(127),
  clipAsset: assetReferenceSchema.optional(),
  loopMode: z.enum(['once', 'loop', 'ping-pong']).optional(),
  rate: finiteNumber.positive().max(64).optional(),
  paused: z.boolean().optional(),
  clock: z.enum(['gameplay', 'ambient']).optional(),
  layer: modelIndex.max(7).optional(),
  mode: z.enum(['override', 'additive']).optional(),
  weight: finiteNumber.min(0).max(1).optional(),
  mask: z.array(modelIndex.max(1023)).max(512).optional(),
});
const modelWireSchema = strict({
  castShadows: z.boolean().optional(),
  receiveShadows: z.boolean().optional(),
  ozzClipCount: modelIndex.max(128),
  activeNodeCount: modelIndex.max(512).optional(),
  structureHash: z.string().regex(/^[a-f0-9]{64}$/u),
  asset: assetReferenceSchema,
  materialOverrides: z
    .array(
      strict({
        slot: modelIndex,
        materialApplication: stageNodeMaterialApplicationSchema.optional(),
        alphaMode: z.enum(['opaque', 'mask', 'blend']).optional(),
        alphaCutoff: finiteNumber.min(0).max(1).optional(),
        doubleSided: z.boolean().optional(),
      }),
    )
    .max(64)
    .optional(),
  scene: modelIndex,
  roots: z.array(modelIndex).min(1).max(512).optional(),
  rootTransformMode: z.enum(['model-owned', 'stage-owned']).optional(),
  nodeOverrides: z
    .array(
      strict({
        node: modelIndex,
        position: spatialVec3Schema.optional(),
        rotation: z.tuple([finiteNumber, finiteNumber, finiteNumber, finiteNumber]).optional(),
        scale: spatialVec3Schema.optional(),
        additive: z.boolean().optional(),
      }),
    )
    .max(512)
    .optional(),
  textures: z
    .array(
      strict({
        slot: modelIndex,
        channel: z.enum(['baseColor', 'metallicRoughness', 'normal', 'occlusion', 'emissive']),
        image: assetReferenceSchema,
      }),
    )
    .max(64)
    .optional(),
  excludedClips: z.array(modelIndex).max(128).optional(),
  playbackCatalog: modelPlaybackCatalogSchema.optional(),
  clips: z.array(modelInitialClipWireSchema).max(128).optional(),
  clipKeys: z.record(z.string().min(1), modelIndex.max(127)).optional(),
  nodeKeys: z.record(z.string().min(1), modelIndex.max(1023)).optional(),
  humanoidBoneKeys: z.record(z.string().min(1), modelIndex.max(1023)).optional(),
  nodeVisibility: z
    .array(strict({ node: modelIndex.max(1023), visible: z.boolean() }))
    .max(512)
    .optional(),
  morphWeights: z.record(z.string().min(1), finiteNumber.min(-4).max(4)).optional(),
  expressionWeights: z.record(z.string().min(1), finiteNumber.min(0).max(1)).optional(),
  gaze: modelGazeSchema.optional(),
  gazeBinding: strict({
    head: modelIndex.max(1023),
    neck: modelIndex.max(1023).optional(),
    chest: modelIndex.max(1023).optional(),
  }).optional(),
  ik: z.array(modelIkSchema).max(4).optional(),
}).refine(
  ({
    excludedClips = [],
    ozzClipCount,
    playbackCatalog,
    clips = [],
    clipKeys,
    nodeKeys,
    nodeVisibility = [],
    morphWeights = {},
    materialOverrides = [],
    textures = [],
    expressionWeights = {},
    gaze,
    gazeBinding,
    ik = [],
  }) => {
    if (
      new Set(materialOverrides.map((entry) => entry.slot)).size !== materialOverrides.length ||
      new Set(textures.map((entry) => `${entry.slot}:${entry.channel}`)).size !== textures.length
    )
      return false;
    const excluded = new Set(excludedClips);
    if (gazeBinding) {
      const parents = playbackCatalog?.nodeParents;
      const writable = playbackCatalog?.writableNodes;
      if (!parents || !writable) return false;
      const isAncestor = (parent: number, child: number) => {
        if (parent === child) return false;
        const visited = new Set<number>();
        let node: number | null = child;
        while (node !== null && node < parents.length && !visited.has(node)) {
          if (node === parent) return true;
          visited.add(node);
          node = parents[node]!;
        }
        return false;
      };
      const { head, neck, chest } = gazeBinding;
      if (![head, neck, chest].every((node) => node === undefined || writable.includes(node)))
        return false;
      if (neck !== undefined && !isAncestor(neck, head)) return false;
      if (chest !== undefined && !isAncestor(chest, neck ?? head)) return false;
    }
    if (gaze && gaze.kind !== 'none' && !gazeBinding && !playbackCatalog?.vrmExpressionKeys)
      return false;
    if (
      Object.keys(expressionWeights).some(
        (name) => !playbackCatalog?.vrmExpressionKeys?.includes(name),
      )
    )
      return false;
    const ikBindings = new Set<string>();
    for (const chain of ik) {
      const binding = chain.binding;
      const key =
        'limb' in binding ? binding.limb : `${binding.start}:${binding.mid}:${binding.end}`;
      if (ikBindings.has(key)) return false;
      ikBindings.add(key);
      if ('limb' in binding && !playbackCatalog?.vrmExpressionKeys) return false;
      if (!('limb' in binding)) {
        const parents = playbackCatalog?.nodeParents;
        const writable = playbackCatalog?.writableNodes;
        if (!parents || !writable || new Set([binding.start, binding.mid, binding.end]).size !== 3)
          return false;
        if (![binding.start, binding.mid, binding.end].every((node) => writable.includes(node)))
          return false;
        const isAncestor = (ancestor: number, descendant: number) => {
          const visited = new Set<number>();
          let node: number | null = descendant;
          while (node !== null && node < parents.length && !visited.has(node)) {
            if (node === ancestor) return true;
            visited.add(node);
            node = parents[node]!;
          }
          return false;
        };
        if (!isAncestor(binding.start, binding.mid) || !isAncestor(binding.mid, binding.end))
          return false;
      }
    }
    if (
      excluded.size !== excludedClips.length ||
      excludedClips.some((clip) => clip >= ozzClipCount)
    )
      return false;
    if (playbackCatalog) {
      if (playbackCatalog.clips.length !== ozzClipCount) return false;
      const blocked = playbackCatalog.blockedTrackingNodes ?? [];
      if (
        new Set(blocked).size !== blocked.length ||
        blocked.some((node) => node >= playbackCatalog.nodeCount)
      )
        return false;
      const parents = playbackCatalog.nodeParents;
      if (parents) {
        if (parents.length !== playbackCatalog.nodeCount) return false;
        for (let start = 0; start < parents.length; ++start) {
          const visited = new Set<number>();
          let current: number | null = start;
          while (current !== null) {
            if (current >= parents.length || visited.has(current)) return false;
            visited.add(current);
            current = parents[current]!;
          }
        }
      }
      const writable = new Set(playbackCatalog.writableNodes);
      const channelKey = (channel: z.infer<typeof modelMorphChannelSchema>) =>
        `${channel.node}:${channel.target}`;
      if (
        (playbackCatalog.morphChannels ?? []).some(({ node }) => node >= playbackCatalog.nodeCount)
      )
        return false;
      const morphChannels = new Set((playbackCatalog.morphChannels ?? []).map(channelKey));
      if (morphChannels.size !== (playbackCatalog.morphChannels ?? []).length) return false;
      const validMorphs = (channels: z.infer<typeof modelMorphChannelSchema>[]) => {
        const keys = channels.map(channelKey);
        return new Set(keys).size === keys.length && keys.every((key) => morphChannels.has(key));
      };
      if (Object.values(playbackCatalog.morphKeys ?? {}).some((channels) => !validMorphs(channels)))
        return false;
      if (
        Object.keys(morphWeights).some(
          (key) => !Object.hasOwn(playbackCatalog.morphKeys ?? {}, key),
        )
      )
        return false;
      if (
        new Set(nodeVisibility.map((entry) => entry.node)).size !== nodeVisibility.length ||
        nodeVisibility.some((entry) => !writable.has(entry.node))
      )
        return false;
      if (
        writable.size !== playbackCatalog.writableNodes.length ||
        playbackCatalog.writableNodes.some((node) => node >= playbackCatalog.nodeCount)
      )
        return false;
      if (
        playbackCatalog.vrmExpressionKeys &&
        new Set(playbackCatalog.vrmExpressionKeys).size !== playbackCatalog.vrmExpressionKeys.length
      )
        return false;
      const externalDefinitions = Object.values(playbackCatalog.externalClips ?? {}).flat();
      if (
        playbackCatalog.externalClipDependencies &&
        (new Set(playbackCatalog.externalClipDependencies).size !==
          playbackCatalog.externalClipDependencies.length ||
          playbackCatalog.externalClipDependencies.some(
            (asset) => !playbackCatalog.externalClips?.[asset],
          ))
      )
        return false;
      for (const [asset, keys] of Object.entries(playbackCatalog.externalClipKeys ?? {})) {
        const definitions = playbackCatalog.externalClips?.[asset];
        if (!definitions || Object.values(keys).some((index) => index >= definitions.length))
          return false;
      }
      if (
        playbackCatalog.clips.some(
          (clip) =>
            (!clip.channels.length && !clip.morphChannels?.length) ||
            clip.expressionChannels !== undefined ||
            clip.lookAt !== undefined,
        ) ||
        externalDefinitions.some((clip) => clip.morphChannels?.length)
      )
        return false;
      for (const clip of [...playbackCatalog.clips, ...externalDefinitions]) {
        if (
          new Set(clip.expressionChannels ?? []).size !== (clip.expressionChannels ?? []).length ||
          new Set((clip.morphChannels ?? []).map(channelKey)).size !==
            (clip.morphChannels ?? []).length
        )
          return false;
        const seenChannels = new Set<string>();
        for (const ch of clip.channels) {
          const key = `${ch.node}:${ch.property}`;
          if (ch.node >= playbackCatalog.nodeCount || seenChannels.has(key)) return false;
          seenChannels.add(key);
        }
      }
      const occupiedLayers = new Set<number>();
      const ownedChannels = new Set<string>();
      for (const entry of clips) {
        const layer = entry.layer ?? 0;
        const definition = entry.clipAsset
          ? playbackCatalog.externalClips?.[entry.clipAsset.id]?.[entry.clip]
          : playbackCatalog.clips[entry.clip];
        if (
          !definition ||
          (entry.mask &&
            (new Set(entry.mask).size !== entry.mask.length ||
              entry.mask.some((node) => !writable.has(node))))
        )
          return false;
        if (definition.channels.some((channel) => !writable.has(channel.node))) return false;
        if (!validMorphs(definition.morphChannels ?? [])) return false;
        if (layer !== 0) {
          if (occupiedLayers.has(layer)) return false;
          occupiedLayers.add(layer);
        } else {
          const channels = [
            ...definition.channels.map((ch) => `trs:${ch.node}:${ch.property}`),
            ...(definition.morphChannels ?? []).map((ch) => `morph:${channelKey(ch)}`),
            ...(definition.expressionChannels ?? []).map((name) => `expression:${name}`),
            ...(definition.lookAt ? ['lookAt'] : []),
          ];
          for (const key of channels) {
            if (ownedChannels.has(key)) return false;
            ownedChannels.add(key);
          }
        }
      }
    } else if (
      nodeVisibility.length ||
      Object.keys(morphWeights).length ||
      Object.keys(expressionWeights).length ||
      gaze !== undefined ||
      ik.length ||
      clips.some((entry) => entry.clipAsset)
    ) {
      return false;
    }
    if (
      clips.some(
        (entry) => !entry.clipAsset && (entry.clip >= ozzClipCount || excluded.has(entry.clip)),
      )
    )
      return false;
    if (clipKeys && Object.values(clipKeys).some((index) => index >= ozzClipCount)) return false;
    const nodeLimit = playbackCatalog ? playbackCatalog.nodeCount : 1024;
    if (nodeKeys && Object.values(nodeKeys).some((index) => index >= nodeLimit)) return false;
    return true;
  },
  'Invalid Model playback metadata or excluded clip',
);
const modelSpawnCatalogSchema = strict({
  sourceRevision: z.string().regex(/^sha256:[0-9a-f]{64}$/u),
  defaultScene: modelIndex.optional(),
  scenes: z
    .array(
      strict({
        name: z.string(),
        model: modelWireSchema,
        roots: z.array(modelIndex.max(1023)).max(512),
        nodeMaterials: z
          .array(
            strict({
              node: modelIndex.max(1023),
              slots: z.array(modelIndex).max(64),
              name: z.string().optional(),
              mesh: modelIndex.max(262143).optional(),
            }),
          )
          .max(512),
        rootKeys: z.record(z.string().min(1), modelIndex.max(1023)),
        nodeBindings: z.record(z.string().min(1), modelIndex.max(1023)).optional(),
        textureKeys: z.record(z.string().min(1), modelIndex),
        unlitMaterials: z.array(modelIndex),
      }),
    )
    .min(1)
    .max(512),
});
const stageNodeWireFields = strict({
  id,
  transform: spatialTransformSchema.optional(),
  modelSocket: modelSocketSchema.optional(),
  visible: z.boolean().optional(),
  bounds: spatialRectSchema.optional(),
  zpos: finiteNumber.optional(),
  zzoom: z.boolean().optional(),
  painterOrder: z.number().int().min(-2147483648).max(2147483647).optional(),
  plane: z.enum(['world-background', 'world-content', 'world-overlay']).optional(),
  anchor: z.boolean().optional(),
  flatten: z.boolean().optional(),
  flattenBounds: spatialRectSchema.optional(),
  gridMesh: spatialGridMeshSchema.optional(),
  flattenMaterialApplication: stageNodeMaterialApplicationSchema.optional(),
  visual: compiledVisualSchema.optional(),
  visualOutput: stageSurfaceSourceSchema.optional(),
  visualColor: z
    .string()
    .regex(/^#(?:[0-9a-fA-F]{3}|[0-9a-fA-F]{6}|[0-9a-fA-F]{8})$/u)
    .optional(),
  sourceUv: normalizedRectSchema.optional(),
  visualClock: z.enum(['gameplay', 'unscaled-presentation']).optional(),
  visualOpacity: finiteNumber.min(0).max(1).optional(),
  scrollPerSecond: z.tuple([finiteNumber, finiteNumber]).optional(),
  canvasLayout: strict({
    layout: layoutReferenceSchema,
    mode: z.enum(['bounds', 'screen']),
    condition: compiledConditionSchema.optional(),
    order: z.number().int().min(-2147483648).max(2147483647).optional(),
    duringModalActivity: z.enum(['hide', 'visible']).optional(),
  }).optional(),
  materialApplication: stageNodeMaterialApplicationSchema.optional(),
  mesh: strict({
    primitive: z.enum(['box', 'plane']),
    size: z.tuple([positiveFiniteNumber, positiveFiniteNumber, positiveFiniteNumber]).optional(),
    texture: assetReferenceSchema.optional(),
    output: stageSurfaceSourceSchema.optional(),
    materialApplication: stageNodeMaterialApplicationSchema.optional(),
    transparent: z.boolean().optional(),
    castShadows: z.boolean().optional(),
    receiveShadows: z.boolean().optional(),
  }).optional(),
  model: modelWireSchema.optional(),
  light: spatialLightSchema.optional(),
  compositing: compositingSchemaFor(assetReferenceSchema).optional(),
  deformation: deformationSchemaFor(assetReferenceSchema).optional(),
  audioSource: stageAudioSourceSchemaFor(assetReferenceSchema).optional(),
  simulationSurface: simulationSurfaceSchemaFor(stageNodeMaterialApplicationSchema).optional(),
  particleEmitter: particleEmitterSchemaFor(stageNodeMaterialApplicationSchema).optional(),
  camera: spatialCameraSchema.optional(),
  inputRegion: spatialInputRegionSchema.optional(),
  inputRegions: z.array(spatialInputRegionSchema.extend({ id })).max(128).optional(),
  colliders: collidersSchema.optional(),
  dropSurface: dropSurfaceSchemaFor(assetReferenceSchema).optional(),
  layoutSurface: strict({
    layout: layoutReferenceSchema,
    surface: id,
    width: z.number().int().min(1).max(MAX_STAGE_SURFACE_AXIS),
    height: z.number().int().min(1).max(MAX_STAGE_SURFACE_AXIS),
    materialApplication: stageNodeMaterialApplicationSchema.optional(),
  })
    .superRefine((value, ctx) => {
      const error = layoutSurfaceSizeError(value);
      if (error) ctx.addIssue({ code: 'custom', path: [], message: error });
    })
    .optional(),
  text: strict({
    content: strict({
      markup: z.enum(['plain', 'active-text']),
      source: z.discriminatedUnion('kind', [
        strict({ kind: z.literal('inline'), text: z.string() }),
        strict({ kind: z.literal('message'), id: z.number().int().nonnegative() }),
      ]),
    }),
    style: id.optional(),
    bounds: spatialRectSchema,
    alignment: z.enum(['start', 'center', 'end']).optional(),
    wrap: z.enum(['none', 'word', 'character']).optional(),
    reveal: finiteNumber.min(0).max(1).optional(),
    revealFeatherGlyphs: positiveFiniteNumber.optional(),
    pixelsPerMeter: positiveFiniteNumber.optional(),
  }).optional(),
  composition: typedReference('composition').optional(),
  inputs: compiledCompositionSchemas.mountValues.optional(),
  bindings: compositionBindingsSchema.optional(),
  motion: z
    .array(
      strict({
        id,
        track: compiledStageMotionTrackSchema.optional(),
        playbackRate: positiveFiniteNumber.max(64).optional(),
        enabled: z.boolean().optional(),
      }),
    )
    .min(1)
    .max(8)
    .optional(),
  reactiveDrivers: z.array(reactiveDriverSchema).max(64).optional(),
  controller: validateControllerSchema(
    stageControllerSchemaFor(
      scriptReferenceSchema,
      assetReferenceSchema,
      materialReferenceSchema,
      animationReferenceSchema,
      typedReference('composition'),
      typedReference('stage'),
      layoutReferenceSchema,
    ).extend({
      inferredDependencies: strict({
        assets: z.array(assetReferenceSchema).optional(),
        models: z.array(assetReferenceSchema).optional(),
        materials: z.array(materialReferenceSchema).optional(),
        animations: z.array(animationReferenceSchema).optional(),
        textStyles: z.array(id).optional(),
        compositions: z.array(typedReference('composition')).optional(),
        audio: z.array(assetReferenceSchema).optional(),
      }).optional(),
      requiresSpatial3D: z.boolean().optional(),
    }),
  ).optional(),
});
export type StageNodeWire = z.infer<typeof stageNodeWireFields> & { children?: StageNodeWire[] };
const stageNodeWireSchema: z.ZodType<StageNodeWire> = z.lazy(() =>
  nativeOperation(
    'spatial.camera-id',
    stageNodeWireFields
      .extend({ children: z.array(stageNodeWireSchema).optional() })
      .refine((node) => node.camera === undefined || node.id !== 'inherit', {
        path: ['id'],
        message: "Camera node ID 'inherit' is reserved for Room mount policy",
      })
      .refine(
        (node) => {
          const tracked = [node.inputRegion, ...(node.inputRegions ?? [])].filter(
            (region) => region?.modelNode !== undefined,
          );
          const sockets = (node.children ?? []).flatMap((child) =>
            child.modelSocket && child.modelSocket.cast === undefined ? [child.modelSocket] : [],
          );
          if (tracked.length === 0 && sockets.length === 0) return true;
          const catalog = node.model?.playbackCatalog;
          const keys = node.model?.nodeKeys ?? {};
          const bones = node.model?.humanoidBoneKeys ?? {};
          const parents = catalog?.nodeParents;
          if (!catalog || !parents) return false;
          const ancestors = new Set<number>();
          const blocked = new Set(catalog.blockedTrackingNodes ?? []);
          const track = (source: Record<string, number>, key: string) => {
            if (!Object.hasOwn(source, key)) return false;
            let current: number | null = source[key]!;
            const path = new Set<number>();
            while (current !== null) {
              if (current >= parents.length || path.has(current) || blocked.has(current))
                return false;
              path.add(current);
              ancestors.add(current);
              current = parents[current]!;
            }
            return true;
          };
          for (const region of tracked)
            if (
              !region?.modelNode ||
              (region.shape !== 'rect' && region.shape !== 'box') ||
              region.sampleVisualAlpha ||
              (region.highlight && region.highlight.kind !== 'none') ||
              region.polygon ||
              !track(keys, region.modelNode)
            )
              return false;
          for (const socket of sockets)
            if (!('bone' in socket ? track(bones, socket.bone) : track(keys, socket.binding)))
              return false;
          return !(node.model?.clips ?? []).some(
            (entry) =>
              entry.clock === 'ambient' &&
              (entry.clipAsset
                ? catalog.externalClips?.[entry.clipAsset.id]?.[entry.clip]
                : catalog.clips[entry.clip]
              )?.channels.some((channel) => ancestors.has(channel.node)),
          );
        },
        {
          path: ['model'],
          message:
            'Invalid tracked Model Node or Model Socket: geometry, ancestry or ambient clip writer',
        },
      ),
  ),
);
const roomMountMappingSchema = z
  .record(
    id,
    z.array(
      strict({
        slotId: id,
        stage: strict({ kind: z.literal('stage'), id: spatialStageId }),
        camera: id.optional(),
        regionBindings: z
          .array(
            strict({
              node: roomDropSurfaceClaimSchema.shape.node,
              regionId: id,
              target: roomHotspotTargetSchema,
            }),
          )
          .optional(),
        slotClaims: z
          .array(
            strict({
              node: z.array(id).min(1).max(128),
              placementId: id,
              group: id.optional(),
              label: compiledTextSchema.optional(),
              occupants: z
                .array(
                  strict({
                    id,
                    interactable: interactableReferenceSchema,
                    condition: compiledConditionSchema,
                    visible: z.boolean().optional(),
                  }),
                )
                .optional(),
            }),
          )
          .optional(),
        signalBindings: z
          .array(
            strict({
              instance: strict({
                compositionInstances: z.array(z.array(id).min(1).max(128)).max(16),
                terminal: z.array(id).min(1).max(128),
              }),
              signalId: z
                .string()
                .min(1)
                .regex(/^[^./~]+$/u),
              target: z.discriminatedUnion('kind', [
                strict({ kind: z.literal('feature'), id }),
                strict({ kind: z.literal('exit'), id }),
              ]),
            }),
          )
          .optional(),
      }),
    ),
  )
  .optional();

export const compiledProjectWireSchema = strict({
  inputActions: projectInputActionsSchema.optional(),
  profiles: strict({ allowMultiple: z.boolean() }).optional(),
  unlocks: z
    .record(
      id,
      strict({
        kind: z.enum(['cg', 'music', 'ending', 'achievement', 'custom']),
        title: strict({
          kind: z.literal('message'),
          id: z.number().int().nonnegative(),
        }).optional(),
        description: strict({
          kind: z.literal('message'),
          id: z.number().int().nonnegative(),
        }).optional(),
        asset: typedReference('asset').optional(),
      }),
    )
    .optional(),
  profileProperties: z
    .record(
      id,
      compiledLayoutStateShapeSchema.refine(
        (shape) => (shape as { hasDefault: boolean }).hasDefault,
        { message: 'Profile Property requires a default.' },
      ),
    )
    .optional(),
  typography: compiledTypographySchema.optional(),
  sessionStages: z.array(strict(compiledStageMountShape)).optional(),
  stages: z
    .array(
      validateActivityScope(
        strict({
          id: spatialStageId,
          space: z.enum(['canvas-2d', 'world-3d']),
          toneMapping: spatialToneMappingSchema.optional(),
          springWind: spatialVec3Schema.optional(),
          audioListener: spatialOutputSchema.shape.camera.optional(),
          continuity: z.enum(['room-local', 'continuous']).optional(),
          cast: z
            .array(
              strict({
                id,
                node: z.array(id).min(1).max(128),
                character: typedReference('character'),
                condition: compiledConditionSchema,
                profileId: id.optional(),
                poseId: id.optional(),
                expressionId: id.optional(),
                appearanceId: id.optional(),
                idleId: id.optional(),
                weight: expressionWeightSchema,
                visible: z.boolean().optional(),
              }),
            )
            .optional(),
          nodes: z.array(stageNodeWireSchema),
          outputs: z
            .array(
              spatialOutputSchema.extend({
                postprocess: z
                  .array(
                    spatialMaterialApplicationSchema.extend({
                      clock: z.enum(stageOutputPassClockValues).optional(),
                    }),
                  )
                  .max(MAX_STAGE_OUTPUT_POSTPROCESS_PASSES)
                  .optional(),
              }),
            )
            .optional(),
          motionTracks: z.array(compiledMotionTrackSchema).optional(),
        }),
      ),
    )
    .optional(),
  compositions: z
    .array(
      validateActivityScope(
        strict({
          id,
          nodes: z.array(stageNodeWireSchema),
          motionTracks: z.array(compiledMotionTrackSchema).optional(),
          inputs: compiledCompositionSchemas.inputs.optional(),
          signals: compositionSignalsSchema.optional(),
          surfaces: compositionSurfacesSchema.optional(),
        }),
      ),
    )
    .optional(),
  motionTracks: z.array(compiledMotionTrackSchema).optional(),
  roomStageMounts: roomMountMappingSchema,
  roomArchetypeStageMounts: roomMountMappingSchema,
  roomArchetypeDropSurfaces: z.record(id, z.array(roomDropSurfaceClaimSchema)).optional(),
  roomDropSurfaces: z.record(id, z.array(roomDropSurfaceClaimSchema)).optional(),
  archetypes: z.array(archetypeDefinitionSchema),
  definitions: strict({
    characters: z.array(characterDefinitionSchema),
    dialogues: z.array(dialogueDefinitionSchema),
    interactables: z.array(interactableDefinitionSchema),
    interactions: z.array(interactionDefinitionSchema),
    maps: z.array(mapDefinitionSchema),
    rooms: z.array(roomDefinitionSchema),
    scenes: z.array(sceneDefinitionSchema),
    verbs: z.array(verbDefinitionSchema),
  }),
  entrypoint: compiledEntrypointSchema,
  flowPrediction: flowPredictionIndexSchema.nullable().optional(),
  localization: strict({
    audioLocales: z.array(z.string().check(z.trim(), z.minLength(1))).optional(),
    catalogs: z.array(localizationCatalogSchema),
    defaultLocale: z.string().check(z.trim(), z.minLength(1)),
    sourceLocale: z.string().check(z.trim(), z.minLength(1)),
    locales: z.array(compiledLocaleSchema),
  }),
  project: strict({
    author: z.string(),
    description: z.string(),
    id,
    name: z.string(),
    version: z.string(),
  }),
  properties: z.array(propertyDefinitionSchema),
  traits: z.array(traitDefinitionSchema),
  inventories: z.array(inventoryDefinitionSchema),
  interactableInstances: z.array(interactableInstanceDeclarationSchema),
  resources: strict({
    assets: z.array(assetResourceSchema),
    animations: z.array(animationResourceSchema).default([]),
    layouts: z.array(layoutResourceSchema),
    materialInterfaces: z.array(compiledMaterialInterfaceSchema),
    scripts: z.array(scriptResourceSchema),
  }),
  saveContract: z.string().regex(COMPILED_PROJECT_SAVE_CONTRACT_PATTERN),
  schema: z.literal(COMPILED_PROJECT_SCHEMA),
  schemaVersion: z.literal(COMPILED_PROJECT_FORMAT_VERSION),
  settings: runtimeSettingsSchema,
  bootstrapModule: scriptReferenceSchema,
  undefinedInteractionProgram: interactionProgramSchema.nullable().optional(),
}).superRefine((project, context) => {
  const collections = [
    { path: ['definitions', 'characters'], records: project.definitions.characters },
    { path: ['definitions', 'dialogues'], records: project.definitions.dialogues },
    { path: ['definitions', 'interactables'], records: project.definitions.interactables },
    { path: ['definitions', 'interactions'], records: project.definitions.interactions },
    { path: ['definitions', 'maps'], records: project.definitions.maps },
    { path: ['definitions', 'rooms'], records: project.definitions.rooms },
    { path: ['definitions', 'scenes'], records: project.definitions.scenes },
    { path: ['definitions', 'verbs'], records: project.definitions.verbs },
    { path: ['traits'], records: project.traits },
    { path: ['archetypes'], records: project.archetypes },
    { path: ['interactableInstances'], records: project.interactableInstances },
    { path: ['resources', 'assets'], records: project.resources.assets },
    { path: ['resources', 'animations'], records: project.resources.animations },
    { path: ['resources', 'layouts'], records: project.resources.layouts },
    { path: ['resources', 'scripts'], records: project.resources.scripts },
  ];
  collections.forEach(({ path, records }) => {
    const ids = new Set<string>();
    records.forEach((record, index) => {
      if (ids.has(record.id))
        context.addIssue({
          code: 'custom',
          message: `Duplicate ID '${record.id}'.`,
          path: [...path, index, 'id'],
        });
      ids.add(record.id);
    });
  });
  // A Composition is space-neutral until mounted. A Canvas Stage must not
  // acquire a Light indirectly through any depth of Composition expansion.
  const compositionById = new Map(project.compositions?.map((entry) => [entry.id, entry.nodes]));
  const lightCompositions = new Set<string>();
  const parents = new Map<string, Set<string>>();
  const inspectLights = (nodes: StageNodeWire[], visitRef: (id: string) => void): boolean => {
    let found = false;
    for (const node of nodes) {
      if (node.light) found = true;
      if (node.composition) visitRef(node.composition.id);
      if (node.children && inspectLights(node.children, visitRef)) found = true;
    }
    return found;
  };
  for (const [id, nodes] of compositionById) {
    if (
      inspectLights(nodes, (dependency) => {
        const dependents = parents.get(dependency) ?? new Set<string>();
        dependents.add(id);
        parents.set(dependency, dependents);
      })
    )
      lightCompositions.add(id);
  }
  // Reverse reachability is cycle-safe and independent of record ordering.
  for (const id of lightCompositions)
    for (const parent of parents.get(id) ?? []) lightCompositions.add(parent);
  project.stages?.forEach((stage, index) => {
    if (stage.space !== 'canvas-2d') return;
    let expandsLight = false;
    inspectLights(stage.nodes, (dependency) => {
      if (lightCompositions.has(dependency)) expandsLight = true;
    });
    if (expandsLight)
      context.addIssue({
        code: 'custom',
        message: 'Canvas2D Stage cannot instantiate a Composition containing a Light.',
        path: ['stages', index, 'nodes'],
      });
  });
  const inlineStages = new Set(
    project.stages
      ?.filter((stage) => stage.id.startsWith('room:') || stage.id.startsWith('archetype:'))
      .map((stage) => stage.id),
  );
  const ownedInlineStages = new Set<string>();
  const standaloneStages = new Set(
    project.stages?.filter((stage) => !inlineStages.has(stage.id)).map((stage) => stage.id),
  );
  const sessionSlots = new Set<string>();
  project.sessionStages?.forEach((mount, index) => {
    if (sessionSlots.has(mount.slotId))
      context.addIssue({
        code: 'custom',
        message: 'Duplicate Session Stage mount slot.',
        path: ['sessionStages', index, 'slotId'],
      });
    sessionSlots.add(mount.slotId);
    if (!standaloneStages.has(mount.stage.id))
      context.addIssue({
        code: 'custom',
        message: 'Session mount must reference a standalone Stage.',
        path: ['sessionStages', index, 'stage'],
      });
  });
  for (const [mapping, prefix, ids] of [
    ['roomStageMounts', 'room', project.definitions.rooms.map((room) => room.id)],
    [
      'roomArchetypeStageMounts',
      'archetype',
      project.archetypes.filter((a) => a.instanceKind === 'room').map((a) => a.id),
    ],
  ] as const) {
    const owners = new Set(ids);
    const stacks = project[mapping] ?? {};
    for (const owner of owners)
      if (!Object.hasOwn(stacks, owner))
        context.addIssue({
          code: 'custom',
          message: 'Room configuration requires an explicit Stage stack.',
          path: [mapping, owner],
        });
    for (const [room, mounts] of Object.entries(stacks)) {
      if (!owners.has(room))
        context.addIssue({
          code: 'custom',
          message: 'Unknown Stage stack owner.',
          path: [mapping, room],
        });
      mounts.forEach((mount, index) => {
        const bound = new Set<string>();
        for (const [bindingIndex, binding] of (mount.regionBindings ?? []).entries()) {
          const findPath = (nodes: StageNodeWire[] | undefined, path: string[]) => {
            let node: StageNodeWire | undefined;
            for (const id of path) {
              node = nodes?.find((item) => item.id === id);
              if (!node) return undefined;
              nodes = node.children;
            }
            return node;
          };
          let nodes = project.stages?.find((stage) => stage.id === mount.stage.id)?.nodes;
          for (const path of binding.node.compositionInstances) {
            const instance = findPath(nodes, path);
            nodes = project.compositions?.find(
              (composition) => composition.id === instance?.composition?.id,
            )?.nodes;
          }
          const node = findPath(nodes, binding.node.terminal);
          const region =
            node?.inputRegions?.find((item) => item.id === binding.regionId) ??
            (node?.id === binding.regionId ? node.inputRegion : undefined);
          const identity = JSON.stringify([binding.node, binding.regionId]);
          if (bound.has(identity) || !region || region.target || region.signal)
            context.addIssue({
              code: 'custom',
              message: 'Binding requires one unique neutral mounted Input Region.',
              path: [mapping, room, index, 'regionBindings', bindingIndex],
            });
          bound.add(identity);
        }
        const identity = mount.stage.id;
        if (!identity.startsWith('room:') && !identity.startsWith('archetype:')) return;
        if (
          identity !== `${prefix}:${room}:${mount.slotId}` ||
          !inlineStages.has(identity) ||
          ownedInlineStages.has(identity)
        )
          context.addIssue({
            code: 'custom',
            message:
              'Inline Stage must exist and be mounted once by its owning Room and local slot.',
            path: [mapping, room, index, 'stage'],
          });
        else ownedInlineStages.add(identity);
      });
    }
  }
  project.stages?.forEach((stage, index) => {
    if (
      (stage.id.startsWith('room:') || stage.id.startsWith('archetype:')) &&
      (stage.continuity === 'continuous' || !ownedInlineStages.has(stage.id))
    )
      context.addIssue({
        code: 'custom',
        message: 'Inline Stage must be room-local and have its owning Room mount.',
        path: ['stages', index, 'id'],
      });
  });
  const propertyIdentities = new Set<string>();
  const voiceLocales = new Set<string>();
  const textLocales = new Set(project.localization.locales.map((locale) => locale.locale));
  for (const [index, locale] of (project.localization.audioLocales ?? []).entries()) {
    if (voiceLocales.has(locale) || textLocales.has(locale))
      context.addIssue({
        code: 'custom',
        message: 'Voice-only locale must be unique and separate from text locales.',
        path: ['localization', 'audioLocales', index],
      });
    voiceLocales.add(locale);
  }
  const realizedVoiceLocales = new Set<string>();
  const assetKinds = new Map(project.resources.assets.map((asset) => [asset.id, asset.kind]));
  const modelMetadata = new Map<string, string>();
  const pendingNodes = [...(project.stages ?? []), ...(project.compositions ?? [])].flatMap(
    (record) => record.nodes,
  );
  while (pendingNodes.length) {
    const node = pendingNodes.pop()!;
    if (node.children) pendingNodes.push(...node.children);
    if (!node.model) continue;
    const { asset, structureHash, ozzClipCount } = node.model;
    const metadata = structureHash + '/' + ozzClipCount;
    if (
      assetKinds.get(asset.id) !== 'model' ||
      (modelMetadata.has(asset.id) && modelMetadata.get(asset.id) !== metadata)
    )
      context.addIssue({
        code: 'custom',
        message: `Invalid or inconsistent Model metadata for ${asset.id}.`,
      });
    modelMetadata.set(asset.id, metadata);
  }
  project.resources.assets.forEach((asset, index) => {
    for (const mapping of asset.localized ?? []) {
      if (!voiceLocales.has(mapping.locale)) continue;
      if (asset.kind !== 'audio')
        context.addIssue({
          code: 'custom',
          message: 'Voice-only locales may only contain audio Asset realizations.',
          path: ['resources', 'assets', index, 'localized'],
        });
      else if (
        mapping.state === 'variant' &&
        mapping.asset &&
        assetKinds.get(mapping.asset.id) === 'audio'
      )
        realizedVoiceLocales.add(mapping.locale);
    }
  });
  for (const [index, locale] of (project.localization.audioLocales ?? []).entries())
    if (!realizedVoiceLocales.has(locale))
      context.addIssue({
        code: 'custom',
        message: 'Voice-only locale requires a localized audio variant.',
        path: ['localization', 'audioLocales', index],
      });
  project.properties.forEach((property, index) => {
    const identity =
      property.scope === 'global' || !('owner' in property)
        ? `registry:${property.id}`
        : property.owner.kind === 'room'
          ? `room:${property.owner.room.id}:${property.id}`
          : property.owner.kind === 'character'
            ? `character:${property.owner.character.id}:${property.id}`
            : `interactable:${property.owner.interactable.id}:${property.id}`;
    if (propertyIdentities.has(identity))
      context.addIssue({
        code: 'custom',
        message: `Duplicate Property identity '${property.id}'.`,
        path: ['properties', index, 'id'],
      });
    propertyIdentities.add(identity);
  });
  for (const scale of ['uiScale', 'textScale'] as const) {
    const policy = project.settings.accessibility[scale];
    if (policy.minimum > policy.maximum) {
      context.addIssue({
        code: 'custom',
        message: 'Accessibility scale minimum must not exceed maximum.',
        path: ['settings', 'accessibility', scale, 'minimum'],
      });
    }
    if (policy.enabled && (policy.minimum > 1 || policy.maximum < 1)) {
      context.addIssue({
        code: 'custom',
        message: 'Enabled accessibility scale range must include 1.0.',
        path: ['settings', 'accessibility', scale],
      });
    }
  }
});

export type CompiledRuntimeValue = z.infer<typeof runtimeValueSchema>;
export type CompiledText = z.infer<typeof compiledTextSchema>;
export type CompiledEffect = z.infer<typeof compiledEffectSchema>;
export type CompiledFlowTarget = z.infer<typeof compiledFlowTargetSchema>;
export type CompiledAssetReference = z.infer<typeof assetReferenceSchema>;
export type CompiledLayoutReference = z.infer<typeof layoutReferenceSchema>;
export type CompiledMaterialReference = z.infer<typeof materialReferenceSchema>;
export type InteractionProgram = z.infer<typeof interactionProgramSchema>;
export type SceneProgram = z.infer<typeof sceneProgramSchema>;
export type DialogueProgram = z.infer<typeof dialogueProgramSchema>;
export type CompiledDiagnostic = z.infer<typeof compiledDiagnosticSchema>;
export type CompiledHotspotRef = z.infer<typeof compiledHotspotRefSchema>;
export type CompiledProjectWire = z.infer<typeof compiledProjectWireSchema>;
export type FlowPredictionIndex = z.infer<typeof flowPredictionIndexSchema>;

export function parseCompiledProjectWire(value: unknown): CompiledProjectWire {
  return compiledProjectWireSchema.parse(value);
}

function compareUnicodeCodePoints(left: string, right: string): number {
  const leftPoints = Array.from(left);
  const rightPoints = Array.from(right);
  const length = Math.min(leftPoints.length, rightPoints.length);
  for (let index = 0; index < length; index += 1) {
    const difference = leftPoints[index]!.codePointAt(0)! - rightPoints[index]!.codePointAt(0)!;
    if (difference !== 0) return difference;
  }
  return leftPoints.length - rightPoints.length;
}

type CanonicalJson =
  | null
  | boolean
  | number
  | string
  | CanonicalJson[]
  | { [key: string]: CanonicalJson };

function canonicalizeJson(value: CanonicalJson): CanonicalJson {
  if (typeof value === 'number') return Object.is(value, -0) ? 0 : value;
  if (value === null || typeof value !== 'object') return value;

  type PendingContainer =
    | { source: CanonicalJson[]; target: CanonicalJson[] }
    | {
        source: { [key: string]: CanonicalJson };
        target: { [key: string]: CanonicalJson };
      };

  const root: CanonicalJson = Array.isArray(value)
    ? Array.from<CanonicalJson>({ length: value.length })
    : {};
  const pending: PendingContainer[] = [
    Array.isArray(value)
      ? { source: value, target: root as CanonicalJson[] }
      : {
          source: value,
          target: root as { [key: string]: CanonicalJson },
        },
  ];

  // Keep this iterative so large compiled-project traversals do not depend on host recursion depth.
  while (pending.length > 0) {
    const current = pending.pop();
    if (!current) continue;

    if (Array.isArray(current.source)) {
      const target = current.target as CanonicalJson[];
      for (let index = 0; index < current.source.length; index += 1) {
        const child = current.source[index]!;
        if (typeof child === 'number') {
          target[index] = Object.is(child, -0) ? 0 : child;
        } else if (Array.isArray(child)) {
          const childTarget = Array.from<CanonicalJson>({ length: child.length });
          target[index] = childTarget;
          pending.push({ source: child, target: childTarget });
        } else if (child !== null && typeof child === 'object') {
          const childTarget: { [key: string]: CanonicalJson } = {};
          target[index] = childTarget;
          pending.push({ source: child, target: childTarget });
        } else {
          target[index] = child;
        }
      }
      continue;
    }

    const target = current.target as { [key: string]: CanonicalJson };
    for (const key of Object.keys(current.source).sort(compareUnicodeCodePoints)) {
      const child = current.source[key]!;
      if (typeof child === 'number') {
        target[key] = Object.is(child, -0) ? 0 : child;
      } else if (Array.isArray(child)) {
        const childTarget = Array.from<CanonicalJson>({ length: child.length });
        target[key] = childTarget;
        pending.push({ source: child, target: childTarget });
      } else if (child !== null && typeof child === 'object') {
        const childTarget: { [key: string]: CanonicalJson } = {};
        target[key] = childTarget;
        pending.push({ source: child, target: childTarget });
      } else {
        target[key] = child;
      }
    }
  }

  return root;
}

/**
 * Produces compact canonical gameplay JSON. It orders object keys recursively,
 * normalizes negative zero, and deliberately preserves every array's order.
 * Compiler stages own definition sorting and authored-sequence preservation.
 */
export function serializeCompiledProjectWire(value: unknown): string {
  return JSON.stringify(canonicalizeJson(parseCompiledProjectWire(value) as CanonicalJson));
}
