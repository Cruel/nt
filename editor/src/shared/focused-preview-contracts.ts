import { z } from 'zod';
import type { PreviewDisplayPreference } from './preview-display';
import { assetKindValues, imageSamplingValues } from './project-schema/authoring-assets';
import { shaderVariantSchema, type ShaderVariant } from './shader-variants';
import { entityIdSchema, expressionWeightSchema } from './project-schema/authoring-common';
import {
  spatialTransformSchema,
  stageNamedInputRegionSchema,
} from './project-schema/authoring-spatial';
import { compositionSchemas } from './project-schema/authoring-composition-contract';

const strict = <T extends z.ZodRawShape>(shape: T) => z.object(shape).strict();
export const sha256Schema = z.string().regex(/^sha256:[0-9a-f]{64}$/);
export type Sha256 = `sha256:${string}`;

export const stageTransformDeltaSchema = strict({
  projectInstanceId: z.string().min(1).max(16384),
  recordId: entityIdSchema,
  baseRevision: sha256Schema,
  nextRevision: sha256Schema,
  retiredOverlayIds: z.array(z.string().min(1).max(16384)).max(8192),
  transforms: z
    .array(
      strict({
        nodeAddress: strict({
          compositionInstances: z.tuple([]),
          terminal: z.array(entityIdSchema).min(1).max(128),
        }),
        transform: spatialTransformSchema,
      }),
    )
    .min(1)
    .max(8192),
}).refine(
  (delta) =>
    delta.baseRevision !== delta.nextRevision &&
    new Set(delta.retiredOverlayIds).size === delta.retiredOverlayIds.length &&
    new Set(delta.transforms.map(({ nodeAddress }) => JSON.stringify(nodeAddress.terminal)))
      .size === delta.transforms.length,
  'Stage transform delta must advance revision and contain unique targets and retired overlays.',
);
export type StageTransformDelta = z.infer<typeof stageTransformDeltaSchema>;

const isValidTransientPatchPointer = (pointer: string): boolean => {
  if (!pointer.startsWith('/') || pointer.length > 16384) return false;
  const parts = pointer.slice(1).split('/');
  if (parts.length === 0 || parts.length > 64) return false;
  if (parts[0] === 'id') return false;
  return parts.every((part) => !/~(?![01])/u.test(part));
};

const isBoundedTransientPatchValue = (value: unknown, depth = 0): boolean => {
  if (depth > 64) return false;
  if (value === null || typeof value === 'boolean') return true;
  if (typeof value === 'number') return Number.isFinite(value);
  if (typeof value === 'string') return value.length <= 16384;
  if (Array.isArray(value)) {
    return (
      value.length <= 8192 && value.every((item) => isBoundedTransientPatchValue(item, depth + 1))
    );
  }
  if (typeof value === 'object') {
    const proto = Object.getPrototypeOf(value);
    if (proto !== Object.prototype && proto !== null) return false;
    const entries = Object.entries(value as Record<string, unknown>);
    return (
      entries.length <= 8192 &&
      entries.every(
        ([key, child]) => key.length <= 16384 && isBoundedTransientPatchValue(child, depth + 1),
      )
    );
  }
  return false;
};

const stageTransientPatchPointerSchema = z
  .string()
  .min(1)
  .max(16384)
  .refine(isValidTransientPatchPointer, 'Invalid or disallowed RFC 6901 transient patch pointer.');

const stageTransientPatchValueSchema = z
  .unknown()
  .refine(
    (value) => value !== undefined && isBoundedTransientPatchValue(value),
    'Transient patch value must be bounded finite JSON.',
  );

export const stageTransientPatchOpSchema = z.discriminatedUnion('op', [
  strict({
    op: z.literal('add'),
    path: stageTransientPatchPointerSchema,
    value: stageTransientPatchValueSchema,
  }),
  strict({
    op: z.literal('replace'),
    path: stageTransientPatchPointerSchema,
    value: stageTransientPatchValueSchema,
  }),
  strict({
    op: z.literal('remove'),
    path: stageTransientPatchPointerSchema,
  }),
]);
export type StageTransientPatchOp = z.infer<typeof stageTransientPatchOpSchema>;

export const stageTransientPatchSchema = strict({
  projectInstanceId: z.string().min(1).max(16384),
  recordId: z.string().min(1).max(16384),
  baseRevision: sha256Schema,
  generation: z.number().int().positive().safe(),
  requestSeq: z.number().int().positive().safe(),
  nodePath: z.array(entityIdSchema).min(1).max(128),
  ops: z.array(stageTransientPatchOpSchema).min(1).max(256),
});
export type StageTransientPatch = z.infer<typeof stageTransientPatchSchema>;

export const stageTransientClearSchema = strict({
  projectInstanceId: z.string().min(1).max(16384),
  recordId: z.string().min(1).max(16384),
  baseRevision: sha256Schema,
  generation: z.number().int().positive().safe(),
  requestSeq: z.number().int().positive().safe(),
});
export type StageTransientClear = z.infer<typeof stageTransientClearSchema>;

export const focusedPreviewDocumentKindValues = [
  'layout-preview',
  'shader-preview',
  'room-preview',
  'stage-preview',
  'model-preview',
  'character-preview',
  'material-preview',
  'composition-preview',
  'text-style-preview',
  'dialogue-speech-preview',
] as const;
export const focusedPreviewDocumentKindSchema = z.enum(focusedPreviewDocumentKindValues);
export type FocusedPreviewDocumentKind = (typeof focusedPreviewDocumentKindValues)[number];
export const previewRootKeySchema = strict({
  kind: focusedPreviewDocumentKindSchema,
  recordId: z.string().min(1),
});
export type PreviewRootKey = z.infer<typeof previewRootKeySchema>;
export interface FocusedPreviewRequest<TInputs = unknown> {
  root: PreviewRootKey;
  inputs: TInputs;
}
export const focusedPreviewRequestSchema = <TInputs extends z.ZodType>(inputSchema: TInputs) =>
  strict({ root: previewRootKeySchema, inputs: inputSchema });

export const previewDisplayPreferenceSchema: z.ZodType<PreviewDisplayPreference> =
  z.discriminatedUnion('mode', [
    strict({ mode: z.literal('project') }),
    strict({
      mode: z.literal('custom'),
      aspectRatio: strict({
        width: z.number().int().positive().safe(),
        height: z.number().int().positive().safe(),
      }),
      orientation: z.enum(['landscape', 'portrait']),
    }),
  ]);
export const roomPreviewInputsSchema = strict({
  displayPreference: previewDisplayPreferenceSchema,
});
export type RoomPreviewInputs = z.infer<typeof roomPreviewInputsSchema>;
export const layoutPreviewInputsSchema = strict({
  displayPreference: previewDisplayPreferenceSchema,
});
const spatialPreviewInputsSchema = strict({
  displayPreference: previewDisplayPreferenceSchema,
  sampleTimeMs: z.number().int().nonnegative().max(86_400_000).nullable().default(null),
});
const springBonePreviewSchema = z.enum(['neutral', 'live']);
const expressionWeightsSchema = z
  .record(z.string().min(1).max(1024), z.number().finite().min(0).max(1))
  .refine((values) => Object.keys(values).length <= 8192);
const externalVrmaSchema = strict({
  assetId: entityIdSchema,
  clip: z.string().min(1).max(1024),
});
const humanoidAuditionFields = {
  springBonePreview: springBonePreviewSchema.optional(),
  expressionWeights: expressionWeightsSchema.optional(),
  externalVrma: externalVrmaSchema.optional(),
};
const modelAuditionLayerSchema = strict({
  layer: z.number().int().min(0).max(7),
  clip: z.string().min(1).max(1024),
  mode: z.enum(['override', 'additive']).optional(),
  weight: z.number().finite().min(0).max(1).optional(),
  mask: z.array(z.string().min(1).max(1024)).max(512).optional(),
  fadeMs: z.number().int().min(0).max(10000).optional(),
  loopMode: z.enum(['once', 'loop', 'ping-pong']).optional(),
  rate: z.number().finite().positive().max(64).optional(),
  paused: z.boolean().optional(),
});
const modelAuditionTarget = {
  nodePath: z.array(entityIdSchema).min(1).max(128),
  assetId: entityIdSchema,
  sourceRevision: z.string().regex(/^sha256:[0-9a-f]{64}$/u),
};
export const modelAuditionSchema = z.union([
  strict({ ...modelAuditionTarget, clip: z.string().min(1).max(1024) }),
  strict({
    ...modelAuditionTarget,
    layers: z
      .array(
        modelAuditionLayerSchema.extend({
          clock: z.enum(['gameplay', 'ambient']).optional(),
        }),
      )
      .max(128),
  }),
]);
export type ModelAudition = z.infer<typeof modelAuditionSchema>;
export type ModelOccurrenceAuditionLayers = Extract<ModelAudition, { layers: unknown }>['layers'];
export const stagePreviewInputsSchema = spatialPreviewInputsSchema.extend({
  springBonePreview: springBonePreviewSchema.optional(),
  modelAudition: modelAuditionSchema.optional(),
  roomContext: strict({ room: entityIdSchema, slot: entityIdSchema }).optional(),
  hotspotFocus: strict({
    nodePath: z.array(entityIdSchema).min(1).max(128),
    storage: z.enum(['single', 'named']),
    regions: z.array(stageNamedInputRegionSchema).max(128),
    selectedRegion: entityIdSchema.nullable(),
    motionId: entityIdSchema.optional(),
  }).optional(),
});
const modelPreviewInputsBaseSchema = strict({
  ...humanoidAuditionFields,
  displayPreference: previewDisplayPreferenceSchema,
  sampleTimeMs: z.number().int().nonnegative().max(86_400_000).nullable().default(null),
  sceneIndex: z.number().int().min(0).max(0xffffffff),
  sourceRevision: z.string().regex(/^sha256:[0-9a-f]{64}$/u),
  clipIndex: z.number().int().min(0).max(127).nullable().optional(),
  morphWeights: z
    .record(z.string().min(1).max(1024), z.number().finite().min(-4).max(4))
    .refine((values) => Object.keys(values).length <= 8192)
    .optional(),
  nodeVisibility: z
    .record(z.string().min(1).max(1024), z.boolean())
    .refine((values) => Object.keys(values).length <= 512)
    .optional(),
  layers: z.array(modelAuditionLayerSchema).max(128).optional(),
});
const exclusiveModelClip = (value: {
  externalVrma?: unknown;
  clipIndex?: number | null;
  layers?: unknown;
}) => !value.externalVrma || (value.clipIndex == null && value.layers === undefined);
const exclusiveModelClipMessage = 'External VRMA audition conflicts with local Model clips.';
export const modelPreviewInputsSchema = modelPreviewInputsBaseSchema.refine(
  exclusiveModelClip,
  exclusiveModelClipMessage,
);
export const modelPreviewWorkingInputsSchema = modelPreviewInputsBaseSchema
  .omit({ displayPreference: true })
  .refine(exclusiveModelClip, exclusiveModelClipMessage);
export type ModelPreviewInputs = z.infer<typeof modelPreviewInputsSchema>;
export const focusedSimulationCommandSchema = z.discriminatedUnion('action', [
  z.object({
    action: z.enum(['play', 'pause', 'restart', 'step', 'impulse', 'burst']),
    value: z.undefined().optional(),
  }),
  z.object({ action: z.literal('speed'), value: z.number().min(0.25).max(2) }),
  z.object({
    action: z.literal('seed'),
    value: z.number().int().min(0).max(0xffffffff).optional(),
  }),
  z.object({ action: z.literal('prewarm'), value: z.number().int().min(0).max(240).optional() }),
  z.object({ action: z.literal('surface'), value: z.number().int().min(0).max(65535) }),
  z.object({ action: z.literal('view'), value: z.number().int().min(0).max(4) }),
]);
export type FocusedSimulationCommand = z.infer<typeof focusedSimulationCommandSchema>;
export const focusedSimulationStateSchema = z.object({
  generation: z.number().int().positive().safe(),
  running: z.boolean(),
  speed: z.number().min(0.25).max(2),
  view: z.number().int().min(0).max(4),
  surface: z.number().int().nonnegative(),
  surfaces: z.array(z.string()).min(1),
  width: z.number().int().positive(),
  height: z.number().int().positive(),
  attachments: z.number().int().min(1).max(4),
  slots: z.number().int().nonnegative(),
  views: z.number().int().nonnegative(),
  bytes: z.number().int().nonnegative().safe(),
  format: z.enum(['RGBA32F', 'RGBA16F', 'fallback']),
  seed: z.number().int().min(0).max(0xffffffff).optional(),
  prewarm: z.number().int().min(0).max(240).optional(),
  particles: z.object({ maxParticles: z.number().int().positive() }).optional(),
});
export type FocusedSimulationState = z.infer<typeof focusedSimulationStateSchema>;

export const materialPreviewInputsSchema = spatialPreviewInputsSchema.extend({
  shape: z.enum(['cube', 'plane']).default('cube'),
});
export const characterPreviewInputsSchema = spatialPreviewInputsSchema.extend({
  ...humanoidAuditionFields,
  characterId: entityIdSchema,
  profileId: entityIdSchema,
  poseId: entityIdSchema,
  expressionId: entityIdSchema,
  weight: expressionWeightSchema,
  appearanceId: entityIdSchema.optional(),
  idleId: entityIdSchema.optional(),
  gestureId: entityIdSchema.optional(),
  speechPreviewLevel: z.number().finite().min(0).max(1).optional(),
  framing: z.enum(['full', 'head']).optional(),
});
export type CharacterPreviewInputs = z.infer<typeof characterPreviewInputsSchema>;
export const dialogueSpeechPreviewInputsSchema = strict({
  displayPreference: previewDisplayPreferenceSchema,
  lineId: entityIdSchema,
  locale: z.string().max(256),
});
export const compositionPreviewInputsSchema = spatialPreviewInputsSchema.extend({
  springBonePreview: springBonePreviewSchema.optional(),
  modelAudition: modelAuditionSchema.optional(),
  space: z.enum(['canvas-2d', 'world-3d']).default('canvas-2d'),
  testInputs: compositionSchemas.values.default({}),
});
export const textStylePreviewInputsSchema = spatialPreviewInputsSchema.extend({
  playback: z.boolean().optional(),
  locale: z.string().max(256).optional(),
  sampleText: z
    .string()
    .max(16 * 1024)
    .optional(),
});
export type LayoutPreviewInputs = z.infer<typeof layoutPreviewInputsSchema>;
export const shaderPreviewInputsSchema = strict({});
export type ShaderPreviewInputs = Record<string, never>;

export const focusedBuiltinTemplateIdValues = [
  'layout-fragment-host-v1',
  'shader-square-v1',
] as const;
export const focusedBuiltinTemplateIdSchema = z.enum(focusedBuiltinTemplateIdValues);
export type FocusedBuiltinTemplateId = (typeof focusedBuiltinTemplateIdValues)[number];

export const FOCUSED_PREVIEW_RESOURCE_LIMITS = {
  maxResourceBytes: 128 * 1024 * 1024,
  maxTotalResourceBytes: 512 * 1024 * 1024,
} as const;

export const FOCUSED_EDITOR_DOCUMENT_LIMITS = {
  maxRequestBytes: 16 * 1024 * 1024,
  maxSourceBytes: 4 * 1024 * 1024,
  maxStringBytes: 16 * 1024,
  maxJsonDepth: 64,
  maxLayouts: 512,
  maxResources: 16_384,
  maxItemsPerArray: 8_192,
  maxAdmissionItemsPerSource: 8_192,
} as const;

const manifestBase = {
  usageRoles: z.array(z.string()),
  logicalPath: z.string().min(1),
  contentHash: sha256Schema,
  byteSize: z.number().int().nonnegative().safe(),
  pinnedFetchPath: z
    .string()
    .regex(/^__focused-prepared\/[a-f0-9]{32}\/(?:0|[1-9]\d*)$/u)
    .optional(),
};
const safeProjectRelativePathSchema = z
  .string()
  .min(1)
  .refine(
    (value) =>
      !value.startsWith('/') &&
      !value.includes('\\') &&
      value
        .split('/')
        .every((segment) => segment.length > 0 && segment !== '.' && segment !== '..'),
    'Path must be a safe project-relative path.',
  );
const projectLogicalPathSchema = z
  .string()
  .startsWith('project:/')
  .refine((value) => {
    const path = value.slice('project:/'.length);
    return (
      path.length > 0 &&
      !path.includes('\\') &&
      path.split('/').every((segment) => segment.length > 0 && segment !== '.' && segment !== '..')
    );
  }, 'Logical path must contain a safe project:/ path.');

const authoringManifestBase = {
  ...manifestBase,
  fetchUrl: z.string().startsWith('noveltea-asset://source/').optional(),
  logicalPath: projectLogicalPathSchema,
  resourceId: z.string().regex(/^asset:.+$/),
  sourceKind: z.literal('authoring-asset'),
  assetId: z.string().min(1),
};

const authoringManifestEntrySchema = z
  .discriminatedUnion('kind', [
    strict({
      ...authoringManifestBase,
      kind: z.literal('image'),
      sampling: z.enum(imageSamplingValues),
      retainAlphaCoverage: z.boolean().optional(),
      retainRegionMaskCoverage: z.boolean().optional(),
    }),
    strict({
      ...authoringManifestBase,
      kind: z.enum(assetKindValues.filter((kind) => kind !== 'image')),
    }),
  ])
  .superRefine((entry, context) => {
    if (Boolean(entry.pinnedFetchPath) === Boolean(entry.fetchUrl))
      context.addIssue({
        code: 'custom',
        path: ['fetchUrl'],
        message: 'Exactly one focused fetch authority is required.',
      });
    if (entry.logicalPath.startsWith('project:/.noveltea/build/prepared-media/'))
      context.addIssue({
        code: 'custom',
        path: ['sourceKind'],
        message: 'Private video streams require prepared-media authority.',
      });
    if (entry.resourceId !== `asset:${entry.assetId}`)
      context.addIssue({
        code: 'custom',
        path: ['resourceId'],
        message: 'Authoring resourceId must equal asset:<assetId>.',
      });
    if (
      entry.kind === 'model'
        ? !entry.pinnedFetchPath ||
          entry.logicalPath !== `project:/assets/.prepared-models/${entry.assetId}/model.ntpm`
        : entry.logicalPath.startsWith('project:/assets/.prepared-models/')
    )
      context.addIssue({
        code: 'custom',
        path: ['logicalPath'],
        message: 'Model geometry requires a pinned canonical prepared path.',
      });
  });

const projectSourceManifestEntrySchema = strict({
  ...manifestBase,
  fetchProjectRelativePath: safeProjectRelativePathSchema.optional(),
  logicalPath: projectLogicalPathSchema,
  resourceId: z.string().startsWith('source:'),
  sourceKind: z.literal('project-source'),
  kind: z.enum(['lua', 'rcss']),
}).superRefine((entry, context) => {
  if (Boolean(entry.pinnedFetchPath) === Boolean(entry.fetchProjectRelativePath))
    context.addIssue({
      code: 'custom',
      path: ['fetchProjectRelativePath'],
      message: 'Exactly one focused fetch authority is required.',
    });
  if (entry.resourceId !== `source:${entry.logicalPath.slice('project:/'.length)}`)
    context.addIssue({
      code: 'custom',
      path: ['resourceId'],
      message: 'Project source resourceId must equal source:<project-relative-path>.',
    });
  if (!entry.pinnedFetchPath && entry.logicalPath !== `project:/${entry.fetchProjectRelativePath}`)
    context.addIssue({
      code: 'custom',
      path: ['logicalPath'],
      message: 'Project source logicalPath must match fetchProjectRelativePath.',
    });
});

const shaderResourceIdPattern = /^shader:.+:(vertex|fragment):(glsl-330|essl-300|metal)$/;

const shaderManifestEntrySchema = strict({
  ...manifestBase,
  fetchProjectRelativePath: safeProjectRelativePathSchema.optional(),
  logicalPath: projectLogicalPathSchema,
  resourceId: z.string().regex(shaderResourceIdPattern),
  sourceKind: z.literal('shader-compiled-output'),
  shaderId: z.string().min(1),
  shaderStage: z.enum(['vertex', 'fragment']),
  shaderVariant: shaderVariantSchema,
  kind: z.literal('shader-binary'),
}).superRefine((entry, context) => {
  if (Boolean(entry.pinnedFetchPath) === Boolean(entry.fetchProjectRelativePath))
    context.addIssue({
      code: 'custom',
      path: ['fetchProjectRelativePath'],
      message: 'Exactly one focused fetch authority is required.',
    });
  if (entry.resourceId !== `shader:${entry.shaderId}:${entry.shaderStage}:${entry.shaderVariant}`)
    context.addIssue({
      code: 'custom',
      path: ['resourceId'],
      message: 'Shader resourceId must equal shader:<id>:<stage>:<variant>.',
    });
});

const preparedMediaShape = (entry: {
  kind: 'video' | 'video-alpha' | 'audio';
  sampling?: 'linear';
  width?: number;
  height?: number;
  logicalPath: string;
}) =>
  entry.kind === 'audio'
    ? entry.width === undefined &&
      entry.height === undefined &&
      entry.sampling === undefined &&
      entry.logicalPath.endsWith('/audio.flac')
    : entry.width !== undefined && entry.height !== undefined && entry.sampling === 'linear';

const preparedMediaManifestEntrySchema = strict({
  ...manifestBase,
  fetchProjectRelativePath: safeProjectRelativePathSchema.optional(),
  logicalPath: projectLogicalPathSchema,
  resourceId: z.string().regex(/^asset:.+$/),
  sourceKind: z.literal('prepared-media'),
  assetId: z.string().min(1),
  kind: z.enum(['video', 'video-alpha', 'audio']),
  sampling: z.literal('linear').optional(),
  width: z.number().int().min(1).max(8192).optional(),
  height: z.number().int().min(1).max(8192).optional(),
}).superRefine((entry, context) => {
  if (Boolean(entry.pinnedFetchPath) === Boolean(entry.fetchProjectRelativePath))
    context.addIssue({
      code: 'custom',
      path: ['fetchProjectRelativePath'],
      message: 'Exactly one focused fetch authority is required.',
    });
  if (
    !preparedMediaShape(entry) ||
    !entry.assetId.startsWith('prepared-video-') ||
    !entry.logicalPath.startsWith('project:/.noveltea/build/prepared-media/') ||
    (!entry.pinnedFetchPath && entry.logicalPath !== `project:/${entry.fetchProjectRelativePath}`)
  )
    context.addIssue({
      code: 'custom',
      path: ['logicalPath'],
      message: 'Prepared video streams require a canonical private Project path.',
    });
  if (entry.resourceId !== `asset:${entry.assetId}`)
    context.addIssue({
      code: 'custom',
      path: ['resourceId'],
      message: 'Prepared media resourceId must equal asset:<assetId>.',
    });
});

const modelImageIdentity = (entry: {
  assetId: string;
  resourceId: string;
  logicalPath: string;
}) => {
  const prefix = `project:/assets/.prepared-models/${entry.assetId}/`;
  if (!entry.logicalPath.startsWith(prefix)) return false;
  const filename = entry.logicalPath.slice(prefix.length);
  const match = /^image-(0|[1-9]\d*)\.(png|jpg)$/u.exec(filename);
  return (
    match !== null &&
    Number(match[1]) <= 0xffffffff &&
    entry.resourceId === `model-image:${entry.assetId}:${filename}`
  );
};

const preparedModelImageFields = {
  resourceId: z.string().startsWith('model-image:'),
  sourceKind: z.literal('prepared-model-image'),
  assetId: z.string().min(1),
  kind: z.literal('model-image'),
  logicalPath: projectLogicalPathSchema,
};

const preparedModelImageManifestEntrySchema = strict({
  ...manifestBase,
  ...preparedModelImageFields,
  pinnedFetchPath: manifestBase.pinnedFetchPath.unwrap(),
  fetchProjectRelativePath: z.never().optional(),
}).refine(modelImageIdentity);

export const previewResourceManifestEntrySchema = z.union([
  authoringManifestEntrySchema,
  projectSourceManifestEntrySchema,
  shaderManifestEntrySchema,
  preparedMediaManifestEntrySchema,
  preparedModelImageManifestEntrySchema,
]);
export type PreviewResourceManifestEntry = z.infer<typeof previewResourceManifestEntrySchema>;

const nativeBase = {
  logicalPath: projectLogicalPathSchema,
  contentHash: sha256Schema,
  byteSize: z.number().int().nonnegative().safe(),
};
export const nativePreviewResourceManifestEntrySchema = z.union([
  z
    .discriminatedUnion('kind', [
      strict({
        ...nativeBase,
        resourceId: z.string().regex(/^asset:.+$/),
        sourceKind: z.literal('authoring-asset'),
        assetId: z.string().min(1),
        kind: z.literal('image'),
        sampling: z.enum(imageSamplingValues),
        retainAlphaCoverage: z.boolean().optional(),
        retainRegionMaskCoverage: z.boolean().optional(),
      }),
      strict({
        ...nativeBase,
        resourceId: z.string().regex(/^asset:.+$/),
        sourceKind: z.literal('authoring-asset'),
        assetId: z.string().min(1),
        kind: z.enum(assetKindValues.filter((kind) => kind !== 'image')),
      }),
    ])
    .superRefine((entry, context) => {
      if (entry.logicalPath.startsWith('project:/.noveltea/build/prepared-media/'))
        context.addIssue({
          code: 'custom',
          path: ['sourceKind'],
          message: 'Private video streams require prepared-media authority.',
        });
      if (entry.resourceId !== `asset:${entry.assetId}`)
        context.addIssue({
          code: 'custom',
          path: ['resourceId'],
          message: 'Authoring resourceId must equal asset:<assetId>.',
        });
      if (
        entry.kind === 'model'
          ? entry.logicalPath !== `project:/assets/.prepared-models/${entry.assetId}/model.ntpm`
          : entry.logicalPath.startsWith('project:/assets/.prepared-models/')
      )
        context.addIssue({
          code: 'custom',
          path: ['logicalPath'],
          message: 'Model geometry requires a canonical prepared path.',
        });
    }),
  strict({ ...nativeBase, ...preparedModelImageFields }).refine(modelImageIdentity),
  strict({
    ...nativeBase,
    resourceId: z.string().regex(/^asset:prepared-video-.+$/),
    sourceKind: z.literal('prepared-media'),
    assetId: z.string().startsWith('prepared-video-'),
    kind: z.enum(['video', 'video-alpha', 'audio']),
    sampling: z.literal('linear').optional(),
    width: z.number().int().min(1).max(8192).optional(),
    height: z.number().int().min(1).max(8192).optional(),
  }).refine(
    (entry) =>
      preparedMediaShape(entry) &&
      entry.resourceId === `asset:${entry.assetId}` &&
      entry.logicalPath.startsWith('project:/.noveltea/build/prepared-media/'),
  ),
  strict({
    ...nativeBase,
    resourceId: z.string().startsWith('source:'),
    sourceKind: z.literal('project-source'),
    kind: z.enum(['lua', 'rcss']),
  }),
  strict({
    ...nativeBase,
    resourceId: z.string().regex(shaderResourceIdPattern),
    sourceKind: z.literal('shader-compiled-output'),
    shaderId: z.string().min(1),
    shaderStage: z.enum(['vertex', 'fragment']),
    shaderVariant: shaderVariantSchema,
    kind: z.literal('shader-binary'),
  }).superRefine((entry, context) => {
    if (entry.resourceId !== `shader:${entry.shaderId}:${entry.shaderStage}:${entry.shaderVariant}`)
      context.addIssue({
        code: 'custom',
        path: ['resourceId'],
        message: 'Shader resourceId must equal shader:<id>:<stage>:<variant>.',
      });
  }),
]);
export type NativePreviewResourceManifestEntry = z.infer<
  typeof nativePreviewResourceManifestEntrySchema
>;
export const projectNativeManifest = (
  entries: readonly PreviewResourceManifestEntry[],
): NativePreviewResourceManifestEntry[] =>
  entries.map((entry) => {
    if (entry.sourceKind === 'authoring-asset')
      return entry.kind === 'image'
        ? {
            resourceId: entry.resourceId,
            sourceKind: entry.sourceKind,
            assetId: entry.assetId,
            logicalPath: entry.logicalPath,
            contentHash: entry.contentHash,
            byteSize: entry.byteSize,
            kind: entry.kind,
            sampling: entry.sampling,
            ...(entry.pinnedFetchPath && entry.retainAlphaCoverage === true
              ? { retainAlphaCoverage: true }
              : {}),
            ...(entry.pinnedFetchPath && entry.retainRegionMaskCoverage === true
              ? { retainRegionMaskCoverage: true }
              : {}),
          }
        : {
            resourceId: entry.resourceId,
            sourceKind: entry.sourceKind,
            assetId: entry.assetId,
            logicalPath: entry.logicalPath,
            contentHash: entry.contentHash,
            byteSize: entry.byteSize,
            kind: entry.kind,
          };
    if (entry.sourceKind === 'project-source')
      return {
        resourceId: entry.resourceId,
        sourceKind: entry.sourceKind,
        logicalPath: entry.logicalPath,
        contentHash: entry.contentHash,
        byteSize: entry.byteSize,
        kind: entry.kind,
      };
    if (entry.sourceKind === 'prepared-media')
      return {
        resourceId: entry.resourceId,
        sourceKind: 'prepared-media' as const,
        assetId: entry.assetId,
        logicalPath: entry.logicalPath,
        contentHash: entry.contentHash,
        byteSize: entry.byteSize,
        kind: entry.kind,
        sampling: entry.sampling,
        width: entry.width,
        height: entry.height,
      };
    if (entry.sourceKind === 'prepared-model-image')
      return {
        resourceId: entry.resourceId,
        sourceKind: entry.sourceKind,
        assetId: entry.assetId,
        logicalPath: entry.logicalPath,
        contentHash: entry.contentHash,
        byteSize: entry.byteSize,
        kind: entry.kind,
      };
    return {
      resourceId: entry.resourceId,
      sourceKind: entry.sourceKind,
      shaderId: entry.shaderId,
      shaderStage: entry.shaderStage,
      shaderVariant: entry.shaderVariant,
      logicalPath: entry.logicalPath,
      contentHash: entry.contentHash,
      byteSize: entry.byteSize,
      kind: entry.kind,
    };
  });

export const focusedRecordPreviewDocumentSchema = strict({
  kind: focusedPreviewDocumentKindSchema,
  recordId: z.string().min(1),
  revision: sha256Schema,
  projectInstanceId: z.string().min(1),
  projectRevision: z.number().int().positive(),
  inputRevision: sha256Schema,
  resourceRevision: sha256Schema,
  resources: z.array(previewResourceManifestEntrySchema),
  data: z.record(z.string(), z.unknown()),
}).superRefine((document, context) => {
  const resourceIds = new Set<string>();
  const fetchPaths = new Map<string, string>();
  const logicalPaths = new Map<string, string>();
  let totalBytes = 0;
  document.resources.forEach((entry, index) => {
    if (entry.byteSize > FOCUSED_PREVIEW_RESOURCE_LIMITS.maxResourceBytes)
      context.addIssue({
        code: 'custom',
        path: ['resources', index, 'byteSize'],
        message: 'Resource exceeds the focused per-resource byte limit.',
      });
    totalBytes += entry.byteSize;
    if (resourceIds.has(entry.resourceId))
      context.addIssue({
        code: 'custom',
        path: ['resources', index, 'resourceId'],
        message: 'Duplicate focused resourceId.',
      });
    resourceIds.add(entry.resourceId);
    const fetchAuthority =
      entry.pinnedFetchPath ??
      (entry.sourceKind === 'authoring-asset' ? entry.fetchUrl : entry.fetchProjectRelativePath);
    for (const [map, path, label] of [
      [fetchPaths, fetchAuthority, 'fetch authority'],
      [logicalPaths, entry.logicalPath, 'logical path'],
    ] as const) {
      if (!path) continue;
      const prior = map.get(path);
      if (prior && prior !== entry.resourceId)
        context.addIssue({
          code: 'custom',
          path: ['resources', index],
          message: `Conflicting focused ${label}.`,
        });
      map.set(path, entry.resourceId);
    }
  });
  if (totalBytes > FOCUSED_PREVIEW_RESOURCE_LIMITS.maxTotalResourceBytes)
    context.addIssue({
      code: 'custom',
      path: ['resources'],
      message: 'Focused resource manifest exceeds the aggregate byte limit.',
    });
});
export type FocusedRecordPreviewDocument = z.infer<typeof focusedRecordPreviewDocumentSchema>;

export const focusedEditorDocumentRequestEnvelopeSchema = strict({
  protocol: z.literal('noveltea.focused-editor-document'),
  protocolVersion: z.literal(1),
  requestId: z.string().min(1),
  applySequence: z.number().int().nonnegative().safe(),
  projectInstanceId: z.string().min(1),
  resourceStageGeneration: z.number().int().nonnegative().safe(),
  kind: focusedPreviewDocumentKindSchema,
  recordId: z.string().min(1),
  revision: sha256Schema,
  resourceRevision: sha256Schema,
  resources: z
    .array(nativePreviewResourceManifestEntrySchema)
    .max(FOCUSED_EDITOR_DOCUMENT_LIMITS.maxResources),
  data: z.record(z.string(), z.unknown()),
});
export type FocusedEditorDocumentRequestEnvelope = z.infer<
  typeof focusedEditorDocumentRequestEnvelopeSchema
>;

/** Adapt host-prepared semantic output to the existing editor transport.
 * The renderer supplies only its local routing identity and revision, never
 * a resource identity or a second semantic projection. */
export function transportPinnedFocusedDocument(
  envelope: FocusedEditorDocumentRequestEnvelope,
  fetchPaths: Readonly<Record<string, string>>,
  identity: Pick<
    FocusedRecordPreviewDocument,
    'projectInstanceId' | 'projectRevision' | 'inputRevision'
  >,
): FocusedRecordPreviewDocument {
  if (
    Object.keys(fetchPaths).length !== envelope.resources.length ||
    envelope.resources.some((entry) => !Object.hasOwn(fetchPaths, entry.resourceId))
  )
    throw new Error('Focused pinned resource registration does not cover the host manifest.');
  return focusedRecordPreviewDocumentSchema.parse({
    ...identity,
    kind: envelope.kind,
    recordId: envelope.recordId,
    revision: envelope.revision,
    resourceRevision: envelope.resourceRevision,
    resources: envelope.resources.map((entry) => ({
      ...entry,
      usageRoles: [],
      pinnedFetchPath: fetchPaths[entry.resourceId],
    })),
    data: envelope.data,
  });
}

export function encodeFocusedEditorDocumentRequest(
  request: FocusedEditorDocumentRequestEnvelope,
): string {
  const parsed = focusedEditorDocumentRequestEnvelopeSchema.parse(request);
  const encoded = JSON.stringify(parsed);
  if (new TextEncoder().encode(encoded).byteLength > FOCUSED_EDITOR_DOCUMENT_LIMITS.maxRequestBytes)
    throw new Error('Focused editor document request exceeds the native request-size limit.');
  return encoded;
}

export const appliedPreviewDocumentResultSchema = strict({
  disposition: z.enum(['applied', 'unchanged', 'superseded']),
  projectInstanceId: z.string().min(1),
  kind: focusedPreviewDocumentKindSchema,
  recordId: z.string().min(1),
  revision: sha256Schema,
  resourceStageGeneration: z.number().int().nonnegative().safe(),
});
export type AppliedPreviewDocumentResult = z.infer<typeof appliedPreviewDocumentResultSchema> & {
  /** Transport-local token taken from the native acknowledgment envelope. */
  sampleGeneration?: number;
};
export interface PreviewDiagnosticScope {
  hostId: string;
  leaseId: string;
  projectInstanceId: string;
  kind: FocusedPreviewDocumentKind;
  recordId: string;
  projectRevision: number;
  inputRevision: string;
  documentRevision?: string;
}
export interface PreviewPreDocumentDiagnosticScope extends Omit<
  PreviewDiagnosticScope,
  'documentRevision'
> {
  documentRevision?: never;
}
export interface PreviewDocumentDiagnosticScope extends PreviewDiagnosticScope {
  documentRevision: string;
}
export interface FocusedPreviewHostCapabilities {
  activeShaderVariant: ShaderVariant;
}

export const playVideoReadinessModeValues = ['wait', 'placeholder'] as const;
export type PlayVideoReadinessMode = (typeof playVideoReadinessModeValues)[number];
export const DEFAULT_PLAY_VIDEO_READINESS_MODE: PlayVideoReadinessMode = 'wait';
export const playVideoReadinessModeSchema = z.enum(playVideoReadinessModeValues);

export const PLACEHOLDER_VIDEO_MAX_SAMPLES = 65_536;
export const PLACEHOLDER_VIDEO_MAX_DIMENSION = 8192;

export const placeholderVideoTimingSchema = strict({
  assetId: entityIdSchema,
  durationMs: z.number().int().positive().safe(),
  width: z.number().int().min(1).max(PLACEHOLDER_VIDEO_MAX_DIMENSION),
  height: z.number().int().min(1).max(PLACEHOLDER_VIDEO_MAX_DIMENSION),
  samples: z
    .array(strict({ durationMs: z.number().int().positive().safe() }))
    .min(1)
    .max(PLACEHOLDER_VIDEO_MAX_SAMPLES),
  sourceRevision: z
    .string()
    .regex(/^sha256:[0-9a-f]{64}$/u)
    .optional(),
}).refine(
  (video) => video.samples.reduce((sum, sample) => sum + sample.durationMs, 0) === video.durationMs,
  'Placeholder video durationMs must equal the sum of verified sample durations.',
);
export type PlaceholderVideoTiming = z.infer<typeof placeholderVideoTimingSchema>;

export type PlaceholderVideoBuildResult =
  | { ok: true; placeholderVideo: PlaceholderVideoTiming }
  | {
      ok: false;
      code: 'missing-timing' | 'invalid-timing' | 'invalid-markers';
      message: string;
    };

/** Convert verified source timestamps into editor-only placeholder sample durations.
 * Returns an explicit diagnostic instead of inventing fallback durations when metadata
 * is missing, non-monotonic, empty, or inconsistent with authored markers. */
export function buildPlaceholderVideoTiming(options: {
  assetId: string;
  timing:
    | {
        sampleTimesMs?: readonly number[];
        endpointMs?: number;
        width?: number;
        height?: number;
        contentHash?: string;
      }
    | null
    | undefined;
  defaultDimensions?: { width: number; height: number };
  markers?: readonly { id: string; timeMs: number }[];
  markerOverrides?: readonly {
    locale: string;
    markers: readonly { id: string; timeMs: number }[];
  }[];
  sourceRevision?: string;
}): PlaceholderVideoBuildResult {
  const { timing } = options;
  if (
    !timing ||
    !Array.isArray(timing.sampleTimesMs) ||
    timing.sampleTimesMs.length === 0 ||
    typeof timing.endpointMs !== 'number' ||
    !Number.isFinite(timing.endpointMs) ||
    timing.endpointMs <= 0
  ) {
    return {
      ok: false,
      code: 'missing-timing',
      message: `Verified timing metadata is unavailable for '${options.assetId}'.`,
    };
  }
  const endpointMs = Math.round(timing.endpointMs);
  if (!Number.isSafeInteger(endpointMs) || endpointMs <= 0) {
    return {
      ok: false,
      code: 'invalid-timing',
      message: `Verified duration is invalid for '${options.assetId}'.`,
    };
  }
  const starts = timing.sampleTimesMs;
  if (starts.length > PLACEHOLDER_VIDEO_MAX_SAMPLES) {
    return {
      ok: false,
      code: 'invalid-timing',
      message: `Sample count (${starts.length}) exceeds limit for '${options.assetId}'.`,
    };
  }
  const samples: { durationMs: number }[] = [];
  let cursor = 0;
  for (let index = 0; index < starts.length; index += 1) {
    const start = starts[index]!;
    if (typeof start !== 'number' || !Number.isFinite(start) || start < 0) {
      return {
        ok: false,
        code: 'invalid-timing',
        message: `Invalid sample timestamp at index ${index} for '${options.assetId}'.`,
      };
    }
    const nextRaw = index + 1 < starts.length ? starts[index + 1]! : endpointMs;
    if (typeof nextRaw !== 'number' || !Number.isFinite(nextRaw) || nextRaw <= start) {
      return {
        ok: false,
        code: 'invalid-timing',
        message: `Non-monotonic sample timestamps at index ${index} for '${options.assetId}'.`,
      };
    }
    const next = Math.min(endpointMs, Math.round(nextRaw));
    const remaining = endpointMs - cursor;
    const minRemaining = starts.length - 1 - index;
    const target =
      index + 1 === starts.length
        ? remaining
        : Math.max(1, Math.min(next - cursor, remaining - minRemaining));
    if (target <= 0 || !Number.isSafeInteger(target)) {
      return {
        ok: false,
        code: 'invalid-timing',
        message: `Could not compute positive sample duration at index ${index} for '${options.assetId}'.`,
      };
    }
    samples.push({ durationMs: target });
    cursor += target;
  }
  if (cursor !== endpointMs) {
    return {
      ok: false,
      code: 'invalid-timing',
      message: `Sample durations (${cursor} ms) do not match verified endpoint (${endpointMs} ms) for '${options.assetId}'.`,
    };
  }
  for (const marker of options.markers ?? []) {
    if (!Number.isFinite(marker.timeMs) || marker.timeMs < 0 || marker.timeMs > endpointMs) {
      return {
        ok: false,
        code: 'invalid-markers',
        message: `Playback Marker '${marker.id}' (${marker.timeMs} ms) exceeds verified duration (${endpointMs} ms).`,
      };
    }
  }
  for (const override of options.markerOverrides ?? []) {
    for (const marker of override.markers) {
      if (!Number.isFinite(marker.timeMs) || marker.timeMs < 0 || marker.timeMs > endpointMs) {
        return {
          ok: false,
          code: 'invalid-markers',
          message: `Playback Marker '${marker.id}' (${override.locale}) exceeds verified duration (${endpointMs} ms).`,
        };
      }
    }
  }
  const width = timing.width ?? options.defaultDimensions?.width ?? 1;
  const height = timing.height ?? options.defaultDimensions?.height ?? 1;
  const sourceRevision =
    options.sourceRevision ??
    (timing.contentHash && /^[0-9a-f]{64}$/u.test(timing.contentHash)
      ? `sha256:${timing.contentHash}`
      : undefined);
  const parsed = placeholderVideoTimingSchema.safeParse({
    assetId: options.assetId,
    durationMs: endpointMs,
    width,
    height,
    samples,
    ...(sourceRevision ? { sourceRevision } : {}),
  });
  if (!parsed.success) {
    return {
      ok: false,
      code: 'invalid-timing',
      message:
        parsed.error.issues[0]?.message ?? `Invalid placeholder timing for '${options.assetId}'.`,
    };
  }
  return { ok: true, placeholderVideo: parsed.data };
}
