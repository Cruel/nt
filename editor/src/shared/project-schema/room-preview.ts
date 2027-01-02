import { z } from 'zod';
import { motionPlaybackPolicySchema, animationMarkerSchema } from './authoring-animations';
import { shaderMaterialProjectWireSchema } from './shader-material-project';
import {
  assetResourceSchema,
  characterDefinitionSchema,
  compiledMaterialApplicationParameterOverrideSchema,
  compiledMaterialApplicationTextureOverrideSchema,
} from './compiled-project';
import { interactableLocationSchema } from './authoring-interactables';

const strict = <T extends z.ZodRawShape>(shape: T) => z.object(shape).strict();
const safeProjectLogicalPath = z
  .string()
  .startsWith('project:/')
  .refine(
    (value) =>
      value.length > 'project:/'.length &&
      !value.includes('\\') &&
      value
        .slice('project:/'.length)
        .split('/')
        .every((segment) => segment.length > 0 && segment !== '.' && segment !== '..'),
    'Expected a safe project:/ logical path.',
  );
const scalar = z.union([z.null(), z.boolean(), z.number().finite(), z.string()]);
const vector2 = strict({ x: z.number().finite(), y: z.number().finite() });
const normalizedRect = strict({
  x: z.number().finite(),
  y: z.number().finite(),
  width: z.number().finite(),
  height: z.number().finite(),
});
const ownerKind = z.enum([
  'room',
  'scene',
  'dialogue',
  'character',
  'interactable',
  'verb',
  'interaction',
  'map',
]);
const definitionCollection = z.enum([
  'rooms',
  'scenes',
  'dialogues',
  'characters',
  'interactables',
  'verbs',
  'interactions',
  'maps',
]);

const scaleRange = strict({
  enabled: z.boolean(),
  minimum: z.number().finite(),
  maximum: z.number().finite(),
});
export const focusedRoomPreviewEnvironmentSchema = strict({
  profile: strict({
    name: z.string(),
    nativeResolution: strict({
      width: z.number().int().positive(),
      height: z.number().int().positive(),
    }),
  }),
  project: strict({
    referenceResolution: strict({
      width: z.number().int().positive(),
      height: z.number().int().positive(),
    }),
    worldRasterPolicy: z.enum(['capped', 'native']),
    barColor: z.string(),
    accessibility: strict({ uiScale: scaleRange, textScale: scaleRange }),
  }),
});

export const focusedRoomIdentityAndVisitSchema = strict({
  roomId: z.string().min(1),
  recordLabel: z.string(),
  displayName: z.string(),
  visit: strict({ visitIndex: z.literal(1), sourceRoomId: z.null(), entryExitId: z.null() }),
});

const propertyIdentity = strict({
  ownerKind,
  ownerId: z.string().min(1),
  propertyId: z.string().min(1),
});
export const focusedLuaAdmissionSchema = strict({
  definitions: z.array(strict({ collection: definitionCollection, id: z.string().min(1) })),
  variableIds: z.array(z.string().min(1)),
  properties: z.array(propertyIdentity),
  interactableLocationIds: z.array(z.string().min(1)),
  compositionDraftCharacterIds: z.array(z.string().min(1)),
  compositionDraftInteractableIds: z.array(z.string().min(1)),
});

export const focusedRoomQueryStateSchema = strict({
  variables: z.array(
    strict({
      id: z.string().min(1),
      type: z.enum(['boolean', 'integer', 'number', 'string', 'enum']),
      value: scalar,
    }),
  ),
  properties: z.array(
    strict({
      ...propertyIdentity.shape,
      result: z.discriminatedUnion('kind', [
        strict({ kind: z.literal('value'), value: scalar }),
        strict({ kind: z.literal('missing') }),
      ]),
    }),
  ),
  definitions: z.array(
    strict({
      collection: definitionCollection,
      id: z.string().min(1),
      displayName: z.string().nullable(),
    }),
  ),
  interactableLocations: z.array(
    strict({
      interactableId: z.string().min(1),
      location: interactableLocationSchema,
    }),
  ),
});

type FocusedConditionValue =
  | { kind: 'always' }
  | { kind: 'all'; conditions: FocusedConditionValue[] }
  | { kind: 'any'; conditions: FocusedConditionValue[] }
  | { kind: 'not'; condition: FocusedConditionValue }
  | {
      kind: 'variable-comparison';
      variableId: string;
      operator:
        | 'equal'
        | 'not-equal'
        | 'less'
        | 'less-equal'
        | 'greater'
        | 'greater-equal'
        | 'truthy'
        | 'falsy';
      value?: z.infer<typeof scalar>;
    }
  | { kind: 'lua-predicate'; source: string }
  | { kind: 'runtime-only'; conditionKind: string };

export const focusedConditionSchema: z.ZodType<FocusedConditionValue> = z.lazy(() =>
  z.discriminatedUnion('kind', [
    strict({ kind: z.literal('always') }),
    strict({ kind: z.literal('all'), conditions: z.array(focusedConditionSchema) }),
    strict({ kind: z.literal('any'), conditions: z.array(focusedConditionSchema) }),
    strict({ kind: z.literal('not'), condition: focusedConditionSchema }),
    strict({
      kind: z.literal('variable-comparison'),
      variableId: z.string().min(1),
      operator: z.enum([
        'equal',
        'not-equal',
        'less',
        'less-equal',
        'greater',
        'greater-equal',
        'truthy',
        'falsy',
      ]),
      value: scalar.optional(),
    }),
    strict({ kind: z.literal('lua-predicate'), source: z.string() }),
    strict({ kind: z.literal('runtime-only'), conditionKind: z.string().min(1) }),
  ]),
);

export const focusedTextSchema = strict({
  markup: z.enum(['plain', 'active-text']),
  source: z.discriminatedUnion('kind', [
    strict({ kind: z.literal('resolved'), text: z.string() }),
    strict({ kind: z.literal('lua-expression'), source: z.string() }),
  ]),
});

const focusedVisualSchema = z.discriminatedUnion('kind', [
  strict({ kind: z.literal('image'), assetId: z.string().min(1) }),
  strict({
    kind: z.literal('animation'),
    animationId: z.string().min(1),
    motionId: z.string().min(1).nullable(),
    playback: motionPlaybackPolicySchema.nullable(),
  }),
]);
const focusedCharacterVisualSchema = strict({
  kind: z.literal('model-3d').optional(),
  profileId: z.string().min(1),
  requestedPoseId: z.string().min(1),
  resolvedPoseId: z.string().min(1),
  expressionId: z.string().min(1),
  appearanceId: z.string().min(1).nullable(),
  idleId: z.string().min(1).nullable(),
  layers: z.array(
    strict({
      id: z.string().min(1),
      role: z.string().min(1).nullable(),
      visual: focusedVisualSchema.nullable(),
      materialId: z.string().min(1).nullable(),
      materialParameters: z.array(compiledMaterialApplicationParameterOverrideSchema).default([]),
      materialTextures: z.array(compiledMaterialApplicationTextureOverrideSchema).default([]),
      offset: vector2,
      scale: z.number().finite(),
      anchor: vector2,
      visible: z.boolean(),
    }),
  ),
  idle: z
    .discriminatedUnion('kind', [
      strict({
        kind: z.enum(['bob', 'sway', 'pulse']),
        amplitude: z.number().finite(),
        periodMs: z.number().int().positive(),
        clock: z.enum(['gameplay', 'unscaled-presentation']),
      }),
    ])
    .nullable(),
});

const focusedHotspotTargetSchema = z.discriminatedUnion('kind', [
  strict({ kind: z.literal('none') }),
  strict({ kind: z.literal('character'), characterId: z.string().min(1) }),
  strict({ kind: z.literal('interactable'), interactableId: z.string().min(1) }),
  strict({
    kind: z.literal('room-feature'),
    roomId: z.string().min(1),
    featureId: z.string().min(1),
  }),
  strict({
    kind: z.literal('interactable-feature'),
    interactableId: z.string().min(1),
    featureId: z.string().min(1),
  }),
  strict({ kind: z.literal('exit'), roomId: z.string().min(1), exitId: z.string().min(1) }),
]);
const focusedAnimationResourceSchema = strict({
  id: z.string().min(1),
  canvas: strict({ width: z.number().int().positive(), height: z.number().int().positive() }),
  defaultMotionId: z.string().min(1),
  motions: z.array(
    strict({
      id: z.string().min(1),
      kind: z.literal('sprite-sequence'),
      markers: z.array(animationMarkerSchema),
      frames: z
        .array(strict({ assetId: z.string().min(1), durationMs: z.number().int().positive() }))
        .min(1),
    }),
  ),
});

export const focusedRoomWorldDefinitionSchema = strict({
  animations: z.array(focusedAnimationResourceSchema).default([]),
  placements: z.array(
    strict({
      id: z.string().min(1),
      bounds: normalizedRect,
      layoutOrder: z.number().int().min(-2147483648).max(2147483647).nullable(),
      label: focusedTextSchema.nullable(),
      layoutId: z.string().min(1).nullable(),
    }),
  ),
  cast: z.array(
    strict({
      entryId: z.string().min(1),
      characterId: z.string().min(1),
      condition: focusedConditionSchema,
      placementId: z.string().min(1),
      enabled: z.boolean(),
      visible: z.boolean(),
      occurrenceVisible: z.boolean(),
      order: z.number().int().min(-2147483648).max(2147483647),
      visual: focusedCharacterVisualSchema,
      stageSlotId: z.string().min(1),
      stageNodePath: z.array(z.string().min(1)).min(1).max(128),
    }),
  ),
  interactables: z.array(
    strict({
      occurrenceId: z.string().min(1),
      interactableId: z.string().min(1),
      condition: focusedConditionSchema,
      placementId: z.string().min(1),
      visual: focusedVisualSchema.nullable(),
      materialId: z.string().min(1).nullable(),
      materialParameters: z.array(compiledMaterialApplicationParameterOverrideSchema),
      materialTextures: z.array(compiledMaterialApplicationTextureOverrideSchema),
      enabled: z.boolean(),
      visible: z.boolean(),
      occurrenceVisible: z.boolean(),
      order: z.number().int().min(-2147483648).max(2147483647),
    }),
  ),
  overlays: z.array(
    strict({
      overlayId: z.string().min(1),
      condition: focusedConditionSchema,
      layoutId: z.string().min(1),
      visible: z.boolean(),
      order: z.number().int().min(-2147483648).max(2147483647),
    }),
  ),
  inputRegions: z.array(
    strict({
      ownerKind: z.literal('interactable'),
      occurrenceId: z.string().min(1).nullable(),
      ownerId: z.string().min(1),
      hotspotId: z.string().min(1),
      label: z.string().min(1),
      condition: focusedConditionSchema,
      inputOrder: z.number().int(),
      target: focusedHotspotTargetSchema,
      cursor: z.string().min(1),
      sourceAssetId: z.string().min(1).nullable(),
      sourceWidth: z.number().int().positive().max(65535),
      sourceHeight: z.number().int().positive().max(65535),
      placementId: z.string().min(1).nullable(),
      inputRegion: strict({
        shape: strict({
          kind: z.literal('rect'),
          bounds: normalizedRect,
          motionTracks: z.array(
            strict({
              motionId: z.string().min(1),
              keyframes: z.array(
                strict({
                  timeMs: z.number().int().nonnegative(),
                  interpolation: z.enum(['hold', 'linear']),
                  active: z.boolean(),
                  bounds: normalizedRect,
                }),
              ),
            }),
          ),
        }),
        polygon: z
          .array(
            strict({ x: z.number().finite().min(0).max(1), y: z.number().finite().min(0).max(1) }),
          )
          .min(3)
          .max(128)
          .optional(),
        alphaMask: z.string().min(1).optional(),
        alphaThreshold: z.number().finite().min(0).max(1).optional(),
        sampleVisualAlpha: z.boolean().optional(),
        hitTolerance: z.number().finite().min(0).max(64).optional(),
        maskMode: z.enum(['alpha', 'alpha-or-luminance', 'indexed']).optional(),
        maskIndex: z.number().int().min(1).max(255).optional(),
      }),
    }),
  ),
});

export const focusedLayoutSourceComponentSchema = z.discriminatedUnion('kind', [
  strict({ kind: z.literal('inline'), text: z.string() }),
  strict({ kind: z.literal('asset'), logicalPath: safeProjectLogicalPath }),
]);
export const focusedLayoutLuaSourceComponentSchema = strict({
  kind: z.literal('inline'),
  text: z.string(),
});

const focusedLayoutContractValueTypeSchema = z.enum(['boolean', 'integer', 'number', 'string']);
const focusedLayoutPersistableValueSchema: z.ZodType<unknown> = z.lazy(() =>
  z.union([
    z.null(),
    z.boolean(),
    z.number().finite(),
    z.string(),
    z.array(focusedLayoutPersistableValueSchema),
    z.record(z.string().min(1), focusedLayoutPersistableValueSchema),
  ]),
);
const focusedLayoutStateShapeSchema: z.ZodType<unknown> = z.lazy(() =>
  z.discriminatedUnion('type', [
    strict({
      type: focusedLayoutContractValueTypeSchema,
      nullable: z.boolean(),
      hasDefault: z.boolean(),
      defaultValue: focusedLayoutPersistableValueSchema.nullable(),
    }),
    strict({
      type: z.literal('array'),
      nullable: z.boolean(),
      hasDefault: z.boolean(),
      defaultValue: focusedLayoutPersistableValueSchema.nullable(),
      items: focusedLayoutStateShapeSchema,
    }),
    strict({
      type: z.literal('object'),
      nullable: z.boolean(),
      hasDefault: z.boolean(),
      defaultValue: focusedLayoutPersistableValueSchema.nullable(),
      fields: z.array(
        strict({
          id: z.string().min(1),
          required: z.boolean(),
          shape: focusedLayoutStateShapeSchema,
        }),
      ),
    }),
  ]),
);
const focusedLayoutHudShapeTypeSchema = z.enum(['boolean', 'integer', 'number', 'string', 'any']);
const focusedLayoutHudShapeSchema: z.ZodType<unknown> = z.lazy(() =>
  z.discriminatedUnion('type', [
    strict({
      type: focusedLayoutHudShapeTypeSchema,
      nullable: z.boolean(),
      hasDefault: z.boolean(),
      defaultValue: focusedLayoutPersistableValueSchema.nullable(),
    }),
    strict({
      type: z.literal('array'),
      nullable: z.boolean(),
      hasDefault: z.boolean(),
      defaultValue: focusedLayoutPersistableValueSchema.nullable(),
      items: focusedLayoutHudShapeSchema,
    }),
    strict({
      type: z.literal('object'),
      nullable: z.boolean(),
      hasDefault: z.boolean(),
      defaultValue: focusedLayoutPersistableValueSchema.nullable(),
      fields: z.array(
        strict({
          id: z.string().min(1),
          required: z.boolean(),
          shape: focusedLayoutHudShapeSchema,
        }),
      ),
    }),
  ]),
);
const focusedLayoutHudContractSchema = strict({
  fields: z.array(
    strict({
      id: z.string().min(1),
      shape: focusedLayoutHudShapeSchema,
    }),
  ),
  events: z.array(
    strict({
      id: z.string().min(1),
      fields: z.array(
        strict({
          id: z.string().min(1),
          required: z.boolean(),
          shape: focusedLayoutHudShapeSchema,
        }),
      ),
    }),
  ),
});
const focusedLayoutContractSchema = strict({
  inputs: z.array(
    strict({
      id: z.string().min(1),
      type: focusedLayoutContractValueTypeSchema,
      nullable: z.boolean(),
      hasDefault: z.boolean(),
      defaultValue: scalar,
    }),
  ),
  signals: z.array(
    strict({
      id: z.string().min(1),
      fields: z.array(
        strict({
          id: z.string().min(1),
          type: focusedLayoutContractValueTypeSchema,
          nullable: z.boolean(),
          required: z.boolean(),
        }),
      ),
    }),
  ),
  state: focusedLayoutStateShapeSchema.nullable(),
  hud: focusedLayoutHudContractSchema.nullable(),
  feeds: z.array(strict({ forwardInput: z.boolean(), id: z.string().min(1) })),
});

export const focusedRoomLayoutDefinitionSchema = strict({
  instanceId: z.string().min(1),
  layoutId: z.string().min(1).nullable(),
  mount: z.discriminatedUnion('kind', [
    strict({ kind: z.literal('game-hud') }),
    strict({
      kind: z.literal('room-overlay'),
      overlayId: z.string().min(1),
      order: z.number().int(),
      visible: z.boolean(),
    }),
    strict({
      kind: z.literal('room-placement'),
      placementId: z.string().min(1),
      order: z.number().int(),
    }),
  ]),
  source: z.discriminatedUnion('kind', [
    strict({ kind: z.literal('builtin-game-hud') }),
    strict({
      kind: z.literal('authored'),
      layoutKind: z.enum(['document', 'fragment']),
      templateId: z.literal('layout-fragment-host-v1').nullable(),
      sourceUrl: safeProjectLogicalPath,
      defaultParent: z.string().nullable(),
      scopedStyles: z.boolean(),
      scriptNamespace: z.string().nullable(),
      rml: focusedLayoutSourceComponentSchema,
      rcss: focusedLayoutSourceComponentSchema,
      lua: focusedLayoutLuaSourceComponentSchema,
    }),
  ]),
  scriptEnabled: z.boolean(),
  containsDedicatedLuaSource: z.boolean(),
  containsExecutableRmlLua: z.boolean(),
  contract: focusedLayoutContractSchema.nullable(),
  scalePolicy: strict({ ui: z.enum(['inherit', 'ignore']), text: z.enum(['inherit', 'ignore']) }),
});

export const focusedRoomUiDefinitionSchema = strict({
  description: focusedTextSchema,
  exits: z.array(
    strict({
      exitId: z.string().min(1),
      label: z.string().min(1),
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
      targetRoomId: z.string().min(1),
      condition: focusedConditionSchema,
    }),
  ),
});

const focusedScriptSourceComponentSchema = z.discriminatedUnion('kind', [
  strict({ kind: z.literal('inline'), text: z.string() }),
  strict({ kind: z.literal('project-file'), logicalPath: safeProjectLogicalPath }),
]);

export const focusedRoomCompositionDefinitionSchema = strict({
  moduleId: z.string().min(1),
  exportName: z.string().min(1),
  source: focusedScriptSourceComponentSchema,
});

export const focusedShaderMaterialProjectSchema = shaderMaterialProjectWireSchema;

export const focusedPreviewCursorSettingsSchema = strict({
  defaultCursor: z.string().min(1),
  pointerCursor: z.string().min(1),
  hotspotCursor: z.string().min(1),
  named: z.array(
    strict({
      id: z.string().min(1),
      logicalPath: safeProjectLogicalPath,
      width: z.number().int().positive(),
      height: z.number().int().positive(),
      hotspotX: z.number().int().nonnegative(),
      hotspotY: z.number().int().nonnegative(),
    }),
  ),
});

export const roomPreviewDocumentSchema = strict({
  schema: z.literal('noveltea.room-preview'),
  environment: focusedRoomPreviewEnvironmentSchema,
  room: focusedRoomIdentityAndVisitSchema,
  luaAdmission: focusedLuaAdmissionSchema,
  queryState: focusedRoomQueryStateSchema,
  shaderMaterials: focusedShaderMaterialProjectSchema,
  cursors: focusedPreviewCursorSettingsSchema,
  world: focusedRoomWorldDefinitionSchema,
  layouts: z.array(focusedRoomLayoutDefinitionSchema),
  ui: focusedRoomUiDefinitionSchema,
  composition: focusedRoomCompositionDefinitionSchema.nullable(),
  modelCharacterCatalog: strict({
    characters: z.array(characterDefinitionSchema).max(8192),
    assets: z.array(assetResourceSchema).max(16384),
  }).optional(),
  // The native spatial decoder validates compiled definitions and resource
  // closure. Empty stacks are explicit; implicit Room Canvases are not admitted.
  spatial: strict({
    stages: z.array(z.record(z.string(), z.unknown())),
    mounts: z.array(strict({ slotId: z.string().min(1), stageId: z.string().min(1) })),
    roomStageMounts: z.record(z.string(), z.array(z.record(z.string(), z.unknown()))),
    compositions: z.array(z.record(z.string(), z.unknown())).optional(),
    motionTracks: z.array(z.record(z.string(), z.unknown())).optional(),
    animations: z.array(z.record(z.string(), z.unknown())).optional(),
    preparedVideos: z.array(z.record(z.string(), z.unknown())).optional(),
    layouts: z.array(z.record(z.string(), z.unknown())).optional(),
    localization: z.record(z.string(), z.unknown()).optional(),
    typography: z.record(z.string(), z.unknown()).optional(),
    controllerResources: z.record(z.string(), z.unknown()).optional(),
  }),
}).superRefine((document, context) => {
  const issue = (path: (string | number)[], message: string) =>
    context.addIssue({ code: 'custom', path, message });
  document.world.cast.forEach((cast, index) => {
    if (cast.visual.kind !== 'model-3d') return;
    const path = ['world', 'cast', index, 'visual'];
    const character = document.modelCharacterCatalog?.characters.find(
      (value) => value.id === cast.characterId,
    );
    const profile = character?.profiles.find((value) => value.id === cast.visual.profileId);
    if (!profile || profile.kind !== 'model-3d' || cast.visual.layers.length)
      issue(path, 'Model Character requires its compiled profile and no layered visuals.');
    else if (
      !document.modelCharacterCatalog?.assets.some(
        (asset) => asset.kind === 'model' && asset.id === profile.asset.id && asset.modelSpawn,
      )
    )
      issue(path, 'Model Character requires its prepared Model asset.');
  });
  if (!Object.hasOwn(document.spatial.roomStageMounts, document.room.roomId))
    issue(['spatial', 'roomStageMounts'], 'Room requires its own Stage stack.');
  else {
    const stack = document.spatial.roomStageMounts[document.room.roomId]!;
    if (
      stack.length !== document.spatial.mounts.length ||
      stack.some((entry, index) => {
        const mount = document.spatial.mounts[index];
        const stage = entry.stage;
        return (
          !mount ||
          entry.slotId !== mount.slotId ||
          typeof stage !== 'object' ||
          stage === null ||
          !('id' in stage) ||
          stage.id !== mount.stageId
        );
      })
    )
      issue(['spatial', 'mounts'], 'Preview mounts must match the Room’s ordered Stage stack.');
  }
  const uniqueIds = <T>(
    values: readonly T[],
    identity: (value: T) => string,
    path: (string | number)[],
  ): Set<string> => {
    const result = new Set<string>();
    values.forEach((value, index) => {
      const id = identity(value);
      if (result.has(id)) issue([...path, index], `Duplicate identity '${id}'.`);
      result.add(id);
    });
    return result;
  };
  const canonicalKeys = <T>(
    values: readonly T[],
    identity: (value: T) => string,
    path: (string | number)[],
  ): string[] => {
    const keys = values.map(identity);
    const canonical = [...new Set(keys)].sort((left, right) => left.localeCompare(right));
    if (JSON.stringify(keys) !== JSON.stringify(canonical))
      issue(path, 'Set-valued array must be sorted and unique by typed identity.');
    return keys;
  };
  const definitionKey = (value: { collection: string; id: string }) =>
    `${value.collection}\u0000${value.id}`;
  const propertyKey = (value: { ownerKind: string; ownerId: string; propertyId: string }) =>
    `${value.ownerKind}\u0000${value.ownerId}\u0000${value.propertyId}`;

  const admissionDefinitionKeys = canonicalKeys(document.luaAdmission.definitions, definitionKey, [
    'luaAdmission',
    'definitions',
  ]);
  const admissionVariableIds = canonicalKeys(document.luaAdmission.variableIds, (value) => value, [
    'luaAdmission',
    'variableIds',
  ]);
  const admissionPropertyKeys = canonicalKeys(document.luaAdmission.properties, propertyKey, [
    'luaAdmission',
    'properties',
  ]);
  const admissionLocationIds = canonicalKeys(
    document.luaAdmission.interactableLocationIds,
    (value) => value,
    ['luaAdmission', 'interactableLocationIds'],
  );
  canonicalKeys(document.luaAdmission.compositionDraftCharacterIds, (value) => value, [
    'luaAdmission',
    'compositionDraftCharacterIds',
  ]);
  canonicalKeys(document.luaAdmission.compositionDraftInteractableIds, (value) => value, [
    'luaAdmission',
    'compositionDraftInteractableIds',
  ]);
  const queryVariableIds = canonicalKeys(document.queryState.variables, (value) => value.id, [
    'queryState',
    'variables',
  ]);
  const queryPropertyKeys = canonicalKeys(document.queryState.properties, propertyKey, [
    'queryState',
    'properties',
  ]);
  const queryDefinitionKeys = canonicalKeys(document.queryState.definitions, definitionKey, [
    'queryState',
    'definitions',
  ]);
  const queryLocationIds = canonicalKeys(
    document.queryState.interactableLocations,
    (value) => value.interactableId,
    ['queryState', 'interactableLocations'],
  );
  canonicalKeys(document.layouts, (value) => value.instanceId, ['layouts']);

  const structuredConditionVariableIds = new Set<string>();
  const collectCondition = (condition: z.infer<typeof focusedConditionSchema>) => {
    if (condition.kind === 'variable-comparison')
      structuredConditionVariableIds.add(condition.variableId);
    else if (condition.kind === 'all' || condition.kind === 'any')
      condition.conditions.forEach(collectCondition);
    else if (condition.kind === 'not') collectCondition(condition.condition);
  };
  document.world.overlays.forEach((value) => collectCondition(value.condition));
  document.world.cast.forEach((value) => collectCondition(value.condition));
  document.world.interactables.forEach((value) => collectCondition(value.condition));
  document.ui.exits.forEach((value) => collectCondition(value.condition));
  const expectedQueryVariables = [
    ...new Set([...admissionVariableIds, ...structuredConditionVariableIds]),
  ].sort((left, right) => left.localeCompare(right));
  if (JSON.stringify(queryVariableIds) !== JSON.stringify(expectedQueryVariables))
    issue(
      ['queryState', 'variables'],
      'Query Variable state must equal Lua admission plus structured-condition Variables.',
    );
  if (JSON.stringify(queryPropertyKeys) !== JSON.stringify(admissionPropertyKeys))
    issue(['queryState', 'properties'], 'Query Property state must exactly match Lua admission.');
  if (JSON.stringify(queryDefinitionKeys) !== JSON.stringify(admissionDefinitionKeys))
    issue(
      ['queryState', 'definitions'],
      'Query Definition state must exactly match Lua admission.',
    );
  if (JSON.stringify(queryLocationIds) !== JSON.stringify(admissionLocationIds))
    issue(
      ['queryState', 'interactableLocations'],
      'Interactable location state must exactly match Lua admission.',
    );

  const admittedCharacters = new Set(
    document.luaAdmission.definitions
      .filter((value) => value.collection === 'characters')
      .map((value) => value.id),
  );
  const admittedInteractables = new Set(
    document.luaAdmission.definitions
      .filter((value) => value.collection === 'interactables')
      .map((value) => value.id),
  );
  document.luaAdmission.compositionDraftCharacterIds.forEach((id, index) => {
    if (!admittedCharacters.has(id))
      issue(
        ['luaAdmission', 'compositionDraftCharacterIds', index],
        'Composition Character mutation requires matching read admission.',
      );
  });
  document.luaAdmission.compositionDraftInteractableIds.forEach((id, index) => {
    if (!admittedInteractables.has(id))
      issue(
        ['luaAdmission', 'compositionDraftInteractableIds', index],
        'Composition Interactable mutation requires matching read admission.',
      );
  });

  const placements = uniqueIds(document.world.placements, (value) => value.id, [
    'world',
    'placements',
  ]);
  uniqueIds(document.world.cast, (value) => value.entryId, ['world', 'cast']);
  uniqueIds(document.world.interactables, (value) => value.occurrenceId, [
    'world',
    'interactables',
  ]);
  const overlayIds = uniqueIds(document.world.overlays, (value) => value.overlayId, [
    'world',
    'overlays',
  ]);
  uniqueIds(document.ui.exits, (value) => value.exitId, ['ui', 'exits']);
  canonicalKeys(document.world.interactables, (value) => value.occurrenceId, [
    'world',
    'interactables',
  ]);
  document.world.cast.forEach((value, index) => {
    if (!placements.has(value.placementId))
      issue(['world', 'cast', index, 'placementId'], 'Referenced Room placement does not exist.');
  });
  document.world.interactables.forEach((value, index) => {
    if (!placements.has(value.placementId))
      issue(
        ['world', 'interactables', index, 'placementId'],
        'Referenced Room placement does not exist.',
      );
  });
  document.world.inputRegions.forEach((region, index) => {
    if (
      !document.world.interactables.some(
        (occurrence) =>
          occurrence.occurrenceId === region.occurrenceId &&
          occurrence.interactableId === region.ownerId &&
          occurrence.placementId === region.placementId,
      )
    )
      issue(
        ['world', 'inputRegions', index, 'occurrenceId'],
        'Input Region requires its owning Interactable occurrence.',
      );
  });
  document.world.placements.forEach((placement, index) => {
    if ((placement.layoutId === null) !== (placement.layoutOrder === null))
      issue(
        ['world', 'placements', index, 'layoutOrder'],
        'Room placement layoutOrder must be present exactly when a Layout is attached.',
      );
  });
  const overlayLayouts = new Map<string, number>();
  const placementLayouts = new Map<string, number>();
  let gameHudCount = 0;
  document.layouts.forEach((layout, index) => {
    if (layout.mount.kind === 'game-hud') {
      gameHudCount += 1;
      if (layout.instanceId !== 'game-hud')
        issue(['layouts', index, 'instanceId'], "Game HUD instanceId must be 'game-hud'.");
      if (layout.source.kind === 'builtin-game-hud' && layout.layoutId !== null)
        issue(['layouts', index, 'layoutId'], 'Built-in Game HUD must have null layoutId.');
    } else if (layout.mount.kind === 'room-overlay') {
      const overlayId = layout.mount.overlayId;
      const overlay = document.world.overlays.find(
        (candidate) => candidate.overlayId === overlayId,
      );
      overlayLayouts.set(overlayId, (overlayLayouts.get(overlayId) ?? 0) + 1);
      if (layout.instanceId !== `room-overlay:${overlayId}`)
        issue(['layouts', index, 'instanceId'], 'Room overlay instanceId is not canonical.');
      if (!overlay)
        issue(
          ['layouts', index, 'mount', 'overlayId'],
          'Layout mount references an unknown overlay.',
        );
      else {
        if (layout.layoutId !== overlay.layoutId)
          issue(['layouts', index, 'layoutId'], 'Layout identity does not match its overlay.');
        if (layout.mount.order !== overlay.order || layout.mount.visible !== overlay.visible)
          issue(
            ['layouts', index, 'mount'],
            'Layout mount does not match overlay order/visibility.',
          );
      }
    } else {
      const placementId = layout.mount.placementId;
      const placement = document.world.placements.find((candidate) => candidate.id === placementId);
      placementLayouts.set(placementId, (placementLayouts.get(placementId) ?? 0) + 1);
      if (layout.instanceId !== `room-placement:${placementId}`)
        issue(
          ['layouts', index, 'instanceId'],
          'Room placement Layout instanceId is not canonical.',
        );
      if (!placement)
        issue(
          ['layouts', index, 'mount', 'placementId'],
          'Layout mount references an unknown Room placement.',
        );
      else {
        if (layout.layoutId !== placement.layoutId)
          issue(
            ['layouts', index, 'layoutId'],
            'Layout identity does not match its Room placement.',
          );
        if (layout.mount.order !== placement.layoutOrder)
          issue(
            ['layouts', index, 'mount', 'order'],
            'Layout mount does not match Room placement Layout order.',
          );
      }
    }
    if (layout.source.kind === 'builtin-game-hud') {
      if (
        layout.mount.kind !== 'game-hud' ||
        layout.scriptEnabled ||
        layout.containsDedicatedLuaSource ||
        layout.containsExecutableRmlLua ||
        layout.contract !== null
      )
        issue(['layouts', index], 'Built-in Game HUD carries invalid authored Layout state.');
      return;
    }
    if (layout.layoutId === null)
      issue(['layouts', index, 'layoutId'], 'Authored Layout requires a layoutId.');
    if (layout.contract === null)
      issue(['layouts', index, 'contract'], 'Authored Layout requires its Mount Contract.');
    if (
      (layout.source.layoutKind === 'fragment') !==
      (layout.source.templateId === 'layout-fragment-host-v1')
    )
      issue(['layouts', index, 'source', 'templateId'], 'Layout templateId does not match kind.');
    if (layout.source.rml.kind === 'asset') {
      if (layout.source.sourceUrl !== layout.source.rml.logicalPath)
        issue(
          ['layouts', index, 'source', 'sourceUrl'],
          'Asset-backed Layout sourceUrl must equal the RML logical path.',
        );
    } else if (layout.layoutId !== null) {
      const expected = `project:/__noveltea_inline_layout_${layout.layoutId.replace(/[^A-Za-z0-9_-]/g, '_')}.rml`;
      if (layout.source.sourceUrl !== expected)
        issue(
          ['layouts', index, 'source', 'sourceUrl'],
          'Inline Layout sourceUrl is not canonical.',
        );
    }
    const expectedDedicated =
      new TextEncoder().encode(layout.source.lua.text.replace(/^\uFEFF/, '')).byteLength > 0;
    if (layout.containsDedicatedLuaSource !== expectedDedicated)
      issue(
        ['layouts', index, 'containsDedicatedLuaSource'],
        'Dedicated Lua presence flag does not match source bytes.',
      );
  });
  document.world.placements.forEach((placement, index) => {
    const count = placementLayouts.get(placement.id) ?? 0;
    if (placement.layoutId && count !== 1)
      issue(
        ['world', 'placements', index, 'layoutId'],
        'Room placement with a Layout requires exactly one matching Layout mount.',
      );
    if (!placement.layoutId && count !== 0)
      issue(
        ['world', 'placements', index, 'layoutId'],
        'Room placement without a Layout cannot own a Layout mount.',
      );
  });
  if (gameHudCount !== 1) issue(['layouts'], 'Focused Room requires exactly one Game HUD Layout.');
  for (const overlayId of overlayIds)
    if (overlayLayouts.get(overlayId) !== 1)
      issue(
        ['world', 'overlays'],
        `Overlay '${overlayId}' requires exactly one Layout definition.`,
      );

  const shaderIds = new Set(Object.keys(document.shaderMaterials.shaders));
  const materialIds = new Set(Object.keys(document.shaderMaterials.materials));
  for (const [materialId, material] of Object.entries(document.shaderMaterials.materials))
    if (!shaderIds.has(material.shader))
      issue(
        ['shaderMaterials', 'materials', materialId, 'shader'],
        `Material references missing Shader '${material.shader}'.`,
      );
  const checkMaterial = (materialId: string | null, path: (string | number)[]) => {
    if (materialId !== null && !materialIds.has(materialId))
      issue(path, `Referenced Material '${materialId}' is absent from shaderMaterials.`);
  };
  document.world.cast.forEach((value, index) => {
    value.visual.layers.forEach((layer, layerIndex) =>
      checkMaterial(layer.materialId, [
        'world',
        'cast',
        index,
        'visual',
        'layers',
        layerIndex,
        'materialId',
      ]),
    );
  });
  document.world.interactables.forEach((value, index) =>
    checkMaterial(value.materialId, ['world', 'interactables', index, 'materialId']),
  );
});

export type RoomPreviewDocument = z.infer<typeof roomPreviewDocumentSchema>;
