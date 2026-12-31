import { z } from 'zod';
import { parseAssetData } from './authoring-assets';
import {
  rasterVisualSchema as visualSchema,
  validateVisualData,
  type Visual,
} from './authoring-animations';
import { resolveMaterialData } from './authoring-materials';
import { materialApplicationSchema } from './authoring-material-applications';
import { entityIdSchema } from './authoring-common';
import { roomRefSchema } from './authoring-flow';
import { inventoryDefinitionSchema } from './authoring-inventories';
import type { AuthoringProject, AuthoringRecordBase } from './authoring-project';
import { withSchemaDocumentation } from './schema-documentation';
import { nativeOperation } from './native-schema-operations';
import { modelAuthoritativeGazeSchema, modelIkIntentSchema } from './authoring-spatial';
import { visemeNames, type Viseme } from './authoring-speech';
import { speechBlipOverrideSchema } from './authoring-typography';

export const characterPreviewBackgroundValues = [
  'transparent',
  'checker',
  'dark',
  'light',
] as const;
export const characterIdleKindValues = ['bob', 'sway', 'pulse'] as const;
export const presentationClockValues = ['gameplay', 'unscaled-presentation'] as const;
export type CharacterPreviewBackground = (typeof characterPreviewBackgroundValues)[number];

export const characterAssetRefSchema = z
  .object({
    $ref: z.object({ collection: z.literal('assets'), id: z.string().min(1) }).strict(),
  })
  .strict();

export const characterMaterialRefSchema = z
  .object({
    $ref: z.object({ collection: z.literal('materials'), id: z.string().min(1) }).strict(),
  })
  .strict();

export const characterVector2Schema = z
  .object({
    x: z.number().finite(),
    y: z.number().finite(),
  })
  .strict();

export const characterPresentationLayerDataSchema = z
  .object({
    id: entityIdSchema,
    label: z.string().min(1, 'Layer label is required.'),
    role: z.string().min(1).nullable().default(null),
  })
  .strict();

export const characterLayerCompositionDataSchema = z
  .object({
    layerId: entityIdSchema,
    visual: visualSchema.nullable().default(null),
    materialApplication: materialApplicationSchema.nullable().default(null),
    offset: characterVector2Schema.default({ x: 0, y: 0 }),
    scale: z.number().finite().positive().default(1),
    anchor: characterVector2Schema.default({ x: 0.5, y: 1 }),
    visible: z.boolean().default(true),
  })
  .strict();

export const characterPoseDataSchema = z
  .object({
    id: entityIdSchema,
    label: z.string().min(1, 'Pose label is required.'),
    layers: z.array(characterLayerCompositionDataSchema).default([]),
  })
  .strict();

const layered2dBlinkFields = { clipId: entityIdSchema, role: z.string().min(1) };
export const layered2dBlinkSchema = z.union([
  z
    .object({
      ...layered2dBlinkFields,
      mode: z.literal('interval').optional(),
      intervalMs: z.number().int().positive(),
    })
    .strict(),
  nativeOperation(
    'character.blink-range',
    z
      .object({
        ...layered2dBlinkFields,
        mode: z.literal('random-range'),
        minIntervalMs: z.number().int().min(100).max(60000),
        maxIntervalMs: z.number().int().min(100).max(60000),
        doubleBlinkChance: z.number().finite().min(0).max(1).optional(),
      })
      .strict()
      .refine((value) => value.minIntervalMs <= value.maxIntervalMs, {
        message: 'Minimum blink interval must not exceed maximum blink interval.',
        path: ['minIntervalMs'],
      }),
  ),
]);

export const layered2dProfileSchema = withSchemaDocumentation(
  z
    .object({
      id: entityIdSchema,
      label: z.string().min(1, 'Profile label is required.'),
      kind: z.literal('layered-2d').optional(),
      layers: z.array(characterPresentationLayerDataSchema).default([]),
      defaultPoseId: entityIdSchema,
      poses: z.array(characterPoseDataSchema).default([]),
      animationClips: z
        .array(
          z
            .object({
              id: entityIdSchema,
              label: z.string().min(1, 'Animation clip label is required.'),
              clock: z.enum(presentationClockValues),
              frames: z
                .array(
                  z
                    .object({
                      durationMs: z.number().int().positive(),
                      layers: z
                        .array(
                          z
                            .object({
                              layerId: entityIdSchema,
                              visual: visualSchema.nullable().optional(),
                              materialApplication: materialApplicationSchema.nullable().optional(),
                              offset: characterVector2Schema.optional(),
                              scale: z.number().finite().positive().optional(),
                              anchor: characterVector2Schema.optional(),
                              visible: z.boolean().optional(),
                            })
                            .strict(),
                        )
                        .default([]),
                    })
                    .strict(),
                )
                .min(1),
            })
            .strict(),
        )
        .default([]),
      automaticAnimations: z
        .object({
          blink: layered2dBlinkSchema.nullable().default(null),
          speaking: z
            .object({
              clipId: entityIdSchema,
              role: z.string().min(1),
              syncMode: z.enum(['auto', 'voice', 'text', 'always']).optional(),
              voiceThreshold: z.number().finite().min(0.005).max(0.5).optional(),
            })
            .strict()
            .nullable()
            .default(null),
        })
        .strict()
        .default({ blink: null, speaking: null }),
    })
    .strict(),
  {
    constraints: [
      'A Character presentation Profile must contain at least one layer and at least one pose, even though omitted fields normalize to empty arrays during editing.',
    ],
  },
);

const selector = z.string().min(1);
const vec3 = z.tuple([z.number().finite(), z.number().finite(), z.number().finite()]);
const fadeMs = z.number().int().min(0).max(10000).optional();
const morphWeights = z.record(selector, z.number().finite().min(-4).max(4));
const mouthWeights = z.record(selector, z.number().finite().min(0).max(1));
const transform = z
  .object({
    position: vec3.optional(),
    rotationDeg: vec3.optional(),
    scale: vec3.optional(),
  })
  .strict();
const nodeOverrides = z.record(
  selector,
  transform.extend({
    mode: z.enum(['replace', 'additive']).optional(),
  }),
);
const materials = z.record(selector, materialApplicationSchema);
const modelBlinkTargets = {
  closeMs: z.number().int().positive().optional(),
  holdMs: z.number().int().nonnegative().optional(),
  openMs: z.number().int().positive().optional(),
  blinkOnGazeShift: z.boolean().optional(),
  gazeShiftThresholdDeg: z.number().finite().positive().max(180).optional(),
  gazeShiftCooldownMs: z.number().int().min(0).max(60000).optional(),
  morphWeights: mouthWeights.optional(),
  clip: selector.optional(),
  vrm: z.literal(true).optional(),
};
const modelBlinkTarget = <T extends z.ZodRawShape>(timing: T) =>
  nativeOperation(
    'character.blink-target',
    z
      .object({ ...timing, ...modelBlinkTargets })
      .strict()
      .refine(
        (v) => {
          const target = v as z.infer<z.ZodObject<typeof modelBlinkTargets>>;
          return (
            [target.morphWeights, target.clip, target.vrm].filter((v) => v !== undefined).length ===
            1
          );
        },
        { message: 'Blink requires exactly one morph, clip, or VRM target.' },
      ),
  );
export const model3dBlinkSchema = z.union([
  modelBlinkTarget({
    mode: z.literal('interval').optional(),
    intervalMs: z.number().int().positive(),
  }),
  nativeOperation(
    'character.blink-range',
    modelBlinkTarget({
      mode: z.literal('random-range'),
      minIntervalMs: z.number().int().min(100).max(60000),
      maxIntervalMs: z.number().int().min(100).max(60000),
      doubleBlinkChance: z.number().finite().min(0).max(1).optional(),
    }).refine((v) => v.minIntervalMs <= v.maxIntervalMs, {
      message: 'Minimum blink interval must not exceed maximum blink interval.',
      path: ['minIntervalMs'],
    }),
  ),
]);
export const model3dVisemeBindingSchema = nativeOperation(
  'character.viseme-binding',
  z
    .object({
      morphWeights: mouthWeights.optional(),
      expressionWeights: mouthWeights.optional(),
    })
    .strict()
    .refine(
      (v) =>
        (v.morphWeights !== undefined && Object.keys(v.morphWeights).length > 0) ||
        (v.expressionWeights !== undefined && Object.keys(v.expressionWeights).length > 0),
      { message: 'Viseme binding requires at least one morph or expression weight.' },
    ),
);
export type Model3dVisemeBinding = z.infer<typeof model3dVisemeBindingSchema>;

export const model3dVisemeBindingsSchema = z
  .object(
    Object.fromEntries(visemeNames.map((name) => [name, model3dVisemeBindingSchema.optional()])) as Record<
      Viseme,
      z.ZodOptional<typeof model3dVisemeBindingSchema>
    >,
  )
  .strict();
export type Model3dVisemeBindings = z.infer<typeof model3dVisemeBindingsSchema>;

const speechFields = {
  syncMode: z.enum(['auto', 'voice', 'text', 'always']).optional(),
  voiceThreshold: z.number().finite().min(0.005).max(0.5).optional(),
  visemes: model3dVisemeBindingsSchema.optional(),
  loudnessEmphasis: z.number().finite().min(0).max(1).optional(),
  visemeSmoothMs: z.number().int().min(0).max(500).optional(),
};
export const model3dSpeakingSchema = z.union([
  z
    .object({
      ...speechFields,
      morphWeights: mouthWeights,
      attackMs: z.number().finite().min(0).max(1000).optional(),
      releaseMs: z.number().finite().min(0).max(2000).optional(),
      gain: z.number().finite().positive().max(16).optional(),
    })
    .strict(),
  z.object({ ...speechFields, clip: selector, layerMask: selector.optional() }).strict(),
  z.object({ ...speechFields, vrm: z.literal(true) }).strict(),
  z
    .object({
      ...speechFields,
      visemes: nativeOperation(
        'character.viseme-bindings-nonempty',
        model3dVisemeBindingsSchema.refine((v) => Object.keys(v).length > 0, {
          message: 'Standalone viseme speaking requires at least one viseme binding.',
        }),
      ),
    })
    .strict(),
]);
export const model3dPoseSchema = z
  .object({
    id: entityIdSchema,
    label: z.string().min(1),
    clip: selector.optional(),
    clipAsset: characterAssetRefSchema.optional(),
    loopMode: z.enum(['loop', 'once', 'ping-pong']).optional(),
    rate: z.number().finite().positive().max(64).optional(),
    nodeOverrides: nodeOverrides.optional(),
    morphWeights: morphWeights.optional(),
    fadeMs,
  })
  .strict();
export const model3dExpressionSmoothingSchema = z.union([
  z
    .object({
      mode: z.literal('smooth-damp').optional(),
      smoothTimeMs: z.number().int().min(0).max(10000).optional(),
    })
    .strict(),
  z
    .object({
      mode: z.literal('spring'),
      stiffness: z.number().finite().min(1).max(2000).optional(),
      dampingRatio: z.number().finite().min(0.1).max(2).optional(),
    })
    .strict(),
]);
export const model3dProfileSchema = z
  .object({
    id: entityIdSchema,
    label: z.string().min(1),
    kind: z.literal('model-3d'),
    asset: characterAssetRefSchema,
    scene: selector.optional(),
    roots: z.array(selector).min(1).max(512).optional(),
    transform: transform.optional(),
    materialOverrides: materials.optional(),
    layerMasks: z.record(selector, z.array(selector).min(1).max(512)).optional(),
    gaze: modelAuthoritativeGazeSchema.optional(),
    gazeBinding: z
      .object({ head: selector, neck: selector.optional(), chest: selector.optional() })
      .strict()
      .optional(),
    ik: z.array(modelIkIntentSchema).max(4).optional(),
    springWind: vec3.optional(),
    expressionSmoothing: model3dExpressionSmoothingSchema.optional(),
    castShadows: z.boolean().optional(),
    receiveShadows: z.boolean().optional(),
    mouthMorphs: z.array(selector).max(512).optional(),
    autoMouthMask: z.boolean().optional(),
    defaultPoseId: entityIdSchema,
    poses: z.array(model3dPoseSchema).default([]),
    automaticAnimations: z
      .object({
        blink: model3dBlinkSchema.nullable().default(null),
        speaking: model3dSpeakingSchema.nullable().default(null),
      })
      .strict()
      .default({ blink: null, speaking: null }),
  })
  .strict();
export const characterPresentationProfileDataSchema = z.union([
  layered2dProfileSchema,
  model3dProfileSchema,
]);

export const characterGestureCueDataSchema = z.discriminatedUnion('kind', [
  z
    .object({
      kind: z.literal('presentation'),
      id: entityIdSchema,
      atMs: z.number().int().nonnegative(),
      event: entityIdSchema,
    })
    .strict(),
  z
    .object({
      kind: z.literal('audio'),
      id: entityIdSchema,
      atMs: z.number().int().nonnegative(),
      asset: characterAssetRefSchema,
      gain: z.number().finite().min(0).max(1).default(1),
      pan: z.number().finite().min(-1).max(1).default(0),
    })
    .strict(),
]);

export const characterGestureDataSchema = z
  .object({
    id: entityIdSchema,
    label: z.string().min(1, 'Gesture label is required.'),
    profiles: z
      .array(
        z.union([
          z
            .object({
              profileId: entityIdSchema,
              clipId: entityIdSchema,
              cues: z.array(characterGestureCueDataSchema).default([]),
            })
            .strict(),
          z
            .object({
              profileId: entityIdSchema,
              clip: selector,
              clipAsset: characterAssetRefSchema.optional(),
              layerMask: selector.optional(),
              fadeInMs: fadeMs,
              fadeOutMs: fadeMs,
              cues: z.array(characterGestureCueDataSchema).default([]),
            })
            .strict(),
        ]),
      )
      .default([]),
  })
  .strict();

export const characterLayerOverrideDataSchema = z
  .object({
    layerId: entityIdSchema,
    visual: visualSchema.nullable().optional(),
    materialApplication: materialApplicationSchema.nullable().optional(),
    visible: z.boolean().optional(),
  })
  .strict();

export const characterProfileLayerOverridesDataSchema = z
  .object({
    profileId: entityIdSchema,
    layers: z.array(characterLayerOverrideDataSchema).default([]),
  })
  .strict();

export const characterExpressionBlinkPolicySchema = z.enum(['inherit', 'block', 'allow']);
export type CharacterExpressionBlinkPolicy = z.infer<typeof characterExpressionBlinkPolicySchema>;

export const characterExpressionMouthPolicySchema = z.enum(['override', 'blend']);
export type CharacterExpressionMouthPolicy = z.infer<typeof characterExpressionMouthPolicySchema>;

export const model3dExpressionOverrideSchema = z
  .object({
    profileId: entityIdSchema,
    morphWeights: morphWeights.optional(),
    expressionWeights: mouthWeights.optional(),
    clip: selector.optional(),
    clipAsset: characterAssetRefSchema.optional(),
    layerMask: selector.optional(),
    materialOverrides: materials.optional(),
    fadeMs,
    blinkPolicy: characterExpressionBlinkPolicySchema.optional(),
    mouthPolicy: characterExpressionMouthPolicySchema.optional(),
  })
  .strict();
export const model3dAppearanceOverrideSchema = z
  .object({
    profileId: entityIdSchema,
    morphWeights: morphWeights.optional(),
    materialOverrides: materials.optional(),
    nodeVisibility: nativeOperation(
      'spatial.model-node-visibility-count',
      z.record(selector, z.boolean()).refine((v) => Object.keys(v).length <= 512, {
        message: 'Model node visibility supports at most 512 nodes.',
      }),
    ).optional(),
  })
  .strict();

export const characterExpressionDataSchema = z
  .object({
    id: entityIdSchema,
    label: z.string().min(1, 'Expression label is required.'),
    profiles: z
      .array(z.union([characterProfileLayerOverridesDataSchema, model3dExpressionOverrideSchema]))
      .default([]),
  })
  .strict();

export const characterAppearanceDataSchema = z
  .object({
    id: entityIdSchema,
    label: z.string().min(1, 'Appearance label is required.'),
    profiles: z
      .array(z.union([characterProfileLayerOverridesDataSchema, model3dAppearanceOverrideSchema]))
      .default([]),
  })
  .strict();

export const characterIdleDataSchema = z
  .object({
    id: entityIdSchema,
    label: z.string().min(1, 'Idle label is required.'),
    kind: z.enum(characterIdleKindValues),
    amplitude: z.number().finite().nonnegative(),
    periodMs: z.number().int().positive(),
    clock: z.enum(presentationClockValues),
    profiles: z
      .array(
        z
          .object({
            profileId: entityIdSchema,
            clip: selector,
            clipAsset: characterAssetRefSchema.optional(),
            mode: z.enum(['override', 'additive']).optional(),
            layerMask: selector.optional(),
            weight: z.number().finite().min(0).max(1).optional(),
          })
          .strict(),
      )
      .optional(),
  })
  .strict();

export const characterDialogueStyleSchema = z
  .object({
    name: z.string().default(''),
    nameColor: z.string().nullable().default(null),
    textColor: z.string().nullable().default(null),
    styleClass: z.string().default(''),
    speechBlip: speechBlipOverrideSchema.optional(),
  })
  .strict();

export const characterInitialWorldLocationSchema = z.discriminatedUnion('kind', [
  z.object({ kind: z.literal('unplaced') }).strict(),
  z.object({ kind: z.literal('room'), room: roomRefSchema }).strict(),
]);

export const characterDataSchema = withSchemaDocumentation(
  z
    .object({
      kind: z.literal('character').default('character'),
      displayName: z.string().default(''),
      dialogue: characterDialogueStyleSchema.default({
        name: '',
        nameColor: null,
        textColor: null,
        styleClass: '',
      }),
      defaults: z
        .object({
          profileId: entityIdSchema,
          expressionId: entityIdSchema,
          appearanceId: entityIdSchema.nullable().default(null),
          idleId: entityIdSchema.nullable().default(null),
        })
        .strict()
        .default({
          profileId: 'stage',
          expressionId: 'neutral',
          appearanceId: null,
          idleId: null,
        }),
      profiles: z.array(characterPresentationProfileDataSchema).default([]),
      expressions: z.array(characterExpressionDataSchema).default([]),
      appearances: z.array(characterAppearanceDataSchema).default([]),
      gestures: z.array(characterGestureDataSchema).default([]),
      idles: z.array(characterIdleDataSchema).default([]),
      inventories: z.array(inventoryDefinitionSchema),
      initialWorldState: z
        .object({
          location: characterInitialWorldLocationSchema,
          enabled: z.boolean(),
          visible: z.boolean(),
        })
        .strict()
        .default({ location: { kind: 'unplaced' }, enabled: true, visible: true }),
    })
    .strict(),
  {
    constraints: [
      'A Character must contain at least one presentation Profile and at least one Expression, even though omitted fields normalize to empty arrays during editing.',
    ],
  },
);

export type CharacterAssetRef = z.infer<typeof characterAssetRefSchema>;
export type CharacterMaterialRef = z.infer<typeof characterMaterialRefSchema>;
export type CharacterPresentationLayerData = z.infer<typeof characterPresentationLayerDataSchema>;
export type CharacterLayerCompositionData = z.infer<typeof characterLayerCompositionDataSchema>;
export type CharacterPoseData = z.infer<typeof characterPoseDataSchema>;
export type CharacterPresentationProfileData = z.infer<
  typeof characterPresentationProfileDataSchema
>;
export type Layered2dProfileData = z.infer<typeof layered2dProfileSchema>;
export type Model3dProfileData = z.infer<typeof model3dProfileSchema>;
export type CharacterLayerOverrideData = z.infer<typeof characterLayerOverrideDataSchema>;
export type CharacterProfileLayerOverridesData = z.infer<
  typeof characterProfileLayerOverridesDataSchema
>;
export type CharacterExpressionData = z.infer<typeof characterExpressionDataSchema>;
export type CharacterAppearanceData = z.infer<typeof characterAppearanceDataSchema>;
export type CharacterGestureCueData = z.infer<typeof characterGestureCueDataSchema>;
export type CharacterGestureData = z.infer<typeof characterGestureDataSchema>;
export type CharacterIdleData = z.infer<typeof characterIdleDataSchema>;
export type CharacterDialogueStyle = z.infer<typeof characterDialogueStyleSchema>;
export type CharacterData = z.infer<typeof characterDataSchema>;
export type LayeredCharacterData = Omit<
  CharacterData,
  'profiles' | 'expressions' | 'appearances' | 'gestures'
> & {
  profiles: Layered2dProfileData[];
  expressions: (Omit<CharacterExpressionData, 'profiles'> & {
    profiles: CharacterProfileLayerOverridesData[];
  })[];
  appearances: (Omit<CharacterAppearanceData, 'profiles'> & {
    profiles: CharacterProfileLayerOverridesData[];
  })[];
  gestures: (Omit<CharacterGestureData, 'profiles'> & {
    profiles: Extract<CharacterGestureData['profiles'][number], { clipId: string }>[];
  })[];
};
export function isLayeredCharacter(data: CharacterData): data is LayeredCharacterData {
  return (
    data.profiles.every((p) => p.kind !== 'model-3d') &&
    [...data.expressions, ...data.appearances].every((e) =>
      e.profiles.every((p) => 'layers' in p),
    ) &&
    data.gestures.every((g) => g.profiles.every((p) => 'clipId' in p))
  );
}

export interface CharacterSchemaDiagnostic {
  severity: 'error' | 'warning' | 'info';
  path: string;
  message: string;
  category?: string;
}

function diagnostic(
  path: string,
  message: string,
  severity: 'error' | 'warning' | 'info' = 'error',
): CharacterSchemaDiagnostic {
  return { severity, path, message, category: 'Characters' };
}

export function parseCharacterData(value: unknown): CharacterData | null {
  const parsed = characterDataSchema.safeParse(value);
  return parsed.success ? parsed.data : null;
}

export function defaultCharacterData(label = 'Character'): LayeredCharacterData {
  const data = characterDataSchema.parse({
    kind: 'character',
    displayName: label,
    dialogue: {
      name: label,
      nameColor: null,
      textColor: null,
      styleClass: '',
    },
    defaults: {
      profileId: 'stage',
      expressionId: 'neutral',
      appearanceId: null,
      idleId: null,
    },
    profiles: [
      {
        id: 'stage',
        label: 'Stage',
        kind: 'layered-2d',
        layers: [{ id: 'body', label: 'Body', role: 'body' }],
        defaultPoseId: 'default',
        animationClips: [],
        automaticAnimations: { blink: null, speaking: null },
        poses: [
          {
            id: 'default',
            label: 'Default',
            layers: [
              {
                layerId: 'body',
                visual: null,
                materialApplication: null,
                offset: { x: 0, y: 0 },
                scale: 1,
                anchor: { x: 0.5, y: 1 },
                visible: true,
              },
            ],
          },
        ],
      },
    ],
    expressions: [
      {
        id: 'neutral',
        label: 'Neutral',
        profiles: [],
      },
    ],
    appearances: [],
    gestures: [],
    idles: [],
    inventories: [],
    initialWorldState: { location: { kind: 'unplaced' }, enabled: true, visible: true },
  });
  if (!isLayeredCharacter(data)) throw new Error('Invalid layered Character initializer.');
  return data;
}

export function isCharacterRecord(
  record: AuthoringRecordBase | undefined | null,
): record is AuthoringRecordBase & { data: CharacterData } {
  return !!record && parseCharacterData(record.data) !== null;
}

function refId(ref: CharacterAssetRef | CharacterMaterialRef | null | undefined): string | null {
  return ref?.$ref.id ?? null;
}

function validateUniqueIds(
  items: Array<{ id: string }>,
  path: string,
  label: string,
  diagnostics: CharacterSchemaDiagnostic[],
) {
  const seen = new Set<string>();
  items.forEach((item, index) => {
    if (seen.has(item.id))
      diagnostics.push(diagnostic(`${path}/${index}/id`, `Duplicate ${label} ID '${item.id}'.`));
    seen.add(item.id);
  });
}

function validateVisual(
  project: AuthoringProject,
  visual: Visual | null,
  path: string,
  diagnostics: CharacterSchemaDiagnostic[],
) {
  if (visual)
    diagnostics.push(
      ...validateVisualData(project, visual, path).map((item) => ({
        ...item,
        category: 'Characters',
      })),
    );
}

function validateMaterialApplication(
  project: AuthoringProject,
  application: z.infer<typeof materialApplicationSchema> | null,
  path: string,
  diagnostics: CharacterSchemaDiagnostic[],
  role: 'engine-2d' | 'engine-3d' = 'engine-2d',
) {
  if (!application) return;
  const id = application.material.$ref.id;
  const material = project.materials[id];
  if (!material) {
    diagnostics.push(diagnostic(`${path}/material/$ref`, `Missing material '${id}'.`));
    return;
  }
  const resolved = resolveMaterialData(project, id).data;
  if (!resolved) {
    diagnostics.push(
      diagnostic(`${path}/material/$ref`, `Material '${id}' has invalid material data.`, 'warning'),
    );
    return;
  }
  if (resolved.role !== role)
    diagnostics.push(
      diagnostic(
        `${path}/material/$ref`,
        `Character ${role === 'engine-2d' ? 'layer' : 'model'} Material must use the ${role} role.`,
      ),
    );
  for (const [name, texture] of Object.entries(application.textures)) {
    const asset = project.assets[texture.source.$ref.id];
    if (!asset)
      diagnostics.push(
        diagnostic(
          `${path}/textures/${name}/source/$ref`,
          `Missing texture asset '${texture.source.$ref.id}'.`,
        ),
      );
    else if (parseAssetData(asset.data)?.kind !== 'image')
      diagnostics.push(
        diagnostic(
          `${path}/textures/${name}/source/$ref`,
          `Material texture override '${name}' must reference an image asset.`,
        ),
      );
  }
}

function validateAudioRef(
  project: AuthoringProject,
  ref: CharacterAssetRef,
  path: string,
  diagnostics: CharacterSchemaDiagnostic[],
) {
  const id = refId(ref);
  if (!id) return;
  const asset = project.assets[id];
  if (!asset) {
    diagnostics.push(diagnostic(`${path}/$ref`, `Missing audio asset '${id}'.`));
    return;
  }
  const data = parseAssetData(asset.data);
  if (!data)
    diagnostics.push(
      diagnostic(`${path}/$ref`, `Asset '${id}' has invalid asset data.`, 'warning'),
    );
  else if (data.kind !== 'audio')
    diagnostics.push(
      diagnostic(`${path}/$ref`, `Audio cue asset '${id}' is ${data.kind}, not audio.`, 'warning'),
    );
}

export function validateCharacterData(
  project: AuthoringProject,
  characterId: string,
  record: AuthoringRecordBase,
): CharacterSchemaDiagnostic[] {
  const diagnostics: CharacterSchemaDiagnostic[] = [];
  const parsed = characterDataSchema.safeParse(record.data);
  const base = `/characters/${characterId}/data`;
  if (!parsed.success) {
    for (const issue of parsed.error.issues)
      diagnostics.push(diagnostic(`${base}/${issue.path.map(String).join('/')}`, issue.message));
    return diagnostics;
  }

  const data = parsed.data;

  if (data.profiles.length === 0)
    diagnostics.push(diagnostic(`${base}/profiles`, 'Character requires at least one profile.'));
  if (data.expressions.length === 0)
    diagnostics.push(
      diagnostic(`${base}/expressions`, 'Character requires at least one expression.'),
    );
  validateUniqueIds(data.profiles, `${base}/profiles`, 'profile', diagnostics);
  validateUniqueIds(data.expressions, `${base}/expressions`, 'expression', diagnostics);
  validateUniqueIds(data.appearances, `${base}/appearances`, 'appearance', diagnostics);
  validateUniqueIds(data.gestures, `${base}/gestures`, 'gesture', diagnostics);
  validateUniqueIds(data.idles, `${base}/idles`, 'idle', diagnostics);

  const profiles = new Set(data.profiles.map((profile) => profile.id));
  const expressions = new Set(data.expressions.map((expression) => expression.id));
  const appearances = new Set(data.appearances.map((appearance) => appearance.id));
  const idles = new Set(data.idles.map((idle) => idle.id));

  if (!profiles.has(data.defaults.profileId))
    diagnostics.push(
      diagnostic(
        `${base}/defaults/profileId`,
        `Missing default profile '${data.defaults.profileId}'.`,
      ),
    );
  if (!expressions.has(data.defaults.expressionId))
    diagnostics.push(
      diagnostic(
        `${base}/defaults/expressionId`,
        `Missing default expression '${data.defaults.expressionId}'.`,
      ),
    );
  if (data.defaults.idleId && !idles.has(data.defaults.idleId))
    diagnostics.push(
      diagnostic(`${base}/defaults/idleId`, `Missing default idle '${data.defaults.idleId}'.`),
    );

  if (data.defaults.appearanceId && !appearances.has(data.defaults.appearanceId))
    diagnostics.push(
      diagnostic(
        `${base}/defaults/appearanceId`,
        `Missing default appearance '${data.defaults.appearanceId}'.`,
      ),
    );

  const validateOverrides = (
    entries: Array<{
      profiles: Array<
        CharacterExpressionData['profiles'][number] | CharacterAppearanceData['profiles'][number]
      >;
    }>,
    collection: 'expressions' | 'appearances',
  ) => {
    entries.forEach((entry, entryIndex) => {
      validateUniqueIds(
        entry.profiles.map((profile) => ({ id: profile.profileId })),
        `${base}/${collection}/${entryIndex}/profiles`,
        'profile override',
        diagnostics,
      );
      entry.profiles.forEach((profileOverride, profileIndex) => {
        const profile = data.profiles.find(
          (candidate) => candidate.id === profileOverride.profileId,
        );
        if (!profile) {
          diagnostics.push(
            diagnostic(
              `${base}/${collection}/${entryIndex}/profiles/${profileIndex}/profileId`,
              `Missing profile '${profileOverride.profileId}'.`,
            ),
          );
          return;
        }
        const path = `${base}/${collection}/${entryIndex}/profiles/${profileIndex}`;
        if (profile.kind === 'model-3d') {
          if ('layers' in profileOverride && profileOverride.layers.length)
            diagnostics.push(diagnostic(path, 'Model profile cannot use layered overrides.'));
          if (!('layers' in profileOverride)) {
            for (const [slot, material] of Object.entries(profileOverride.materialOverrides ?? {}))
              validateMaterialApplication(
                project,
                material,
                `${path}/materialOverrides/${slot}`,
                diagnostics,
                'engine-3d',
              );
            if (
              'layerMask' in profileOverride &&
              profileOverride.layerMask &&
              !profile.layerMasks?.[profileOverride.layerMask]
            )
              diagnostics.push(diagnostic(`${path}/layerMask`, 'Unknown model layer mask.'));
          }
          return;
        }
        if (!('layers' in profileOverride)) {
          diagnostics.push(diagnostic(path, 'Layered profile cannot use model overrides.'));
          return;
        }
        const layerIds = new Set(profile.layers.map((layer) => layer.id));
        validateUniqueIds(
          profileOverride.layers.map((layer) => ({ id: layer.layerId })),
          `${base}/${collection}/${entryIndex}/profiles/${profileIndex}/layers`,
          'layer override',
          diagnostics,
        );
        profileOverride.layers.forEach((layer, layerIndex) => {
          const path = `${base}/${collection}/${entryIndex}/profiles/${profileIndex}/layers/${layerIndex}`;
          if (!layerIds.has(layer.layerId))
            diagnostics.push(diagnostic(`${path}/layerId`, `Missing layer '${layer.layerId}'.`));
          if (layer.visual !== undefined)
            validateVisual(project, layer.visual, `${path}/visual`, diagnostics);
          if (layer.materialApplication !== undefined)
            validateMaterialApplication(
              project,
              layer.materialApplication,
              `${path}/materialApplication`,
              diagnostics,
            );
        });
      });
    });
  };

  data.profiles.forEach((profile, profileIndex) => {
    const profilePath = `${base}/profiles/${profileIndex}`;
    if (profile.kind === 'model-3d') {
      const asset = project.assets[profile.asset.$ref.id];
      if (parseAssetData(asset?.data)?.kind !== 'model')
        diagnostics.push(
          diagnostic(`${profilePath}/asset/$ref`, 'Model profile requires a Model Asset.'),
        );
      validateUniqueIds(profile.poses, `${profilePath}/poses`, 'pose', diagnostics);
      if (!profile.poses.some((pose) => pose.id === profile.defaultPoseId))
        diagnostics.push(diagnostic(`${profilePath}/defaultPoseId`, 'Missing default pose.'));
      if (profile.mouthMorphs) {
        const seen = new Set<string>();
        profile.mouthMorphs.forEach((morph, morphIndex) => {
          if (seen.has(morph))
            diagnostics.push(
              diagnostic(
                `${profilePath}/mouthMorphs/${morphIndex}`,
                `Duplicate mouth morph '${morph}'.`,
              ),
            );
          seen.add(morph);
        });
      }
      for (const [slot, material] of Object.entries(profile.materialOverrides ?? {}))
        validateMaterialApplication(
          project,
          material,
          `${profilePath}/materialOverrides/${slot}`,
          diagnostics,
          'engine-3d',
        );
      const speaking = profile.automaticAnimations.speaking;
      if (
        speaking &&
        'layerMask' in speaking &&
        speaking.layerMask &&
        !profile.layerMasks?.[speaking.layerMask]
      )
        diagnostics.push(
          diagnostic(
            `${profilePath}/automaticAnimations/speaking/layerMask`,
            'Unknown model layer mask.',
          ),
        );
      return;
    }
    if (profile.layers.length === 0)
      diagnostics.push(diagnostic(`${profilePath}/layers`, 'Profile requires at least one layer.'));
    if (profile.poses.length === 0)
      diagnostics.push(diagnostic(`${profilePath}/poses`, 'Profile requires at least one pose.'));
    validateUniqueIds(profile.layers, `${profilePath}/layers`, 'layer', diagnostics);
    validateUniqueIds(profile.poses, `${profilePath}/poses`, 'pose', diagnostics);
    validateUniqueIds(
      profile.animationClips,
      `${profilePath}/animationClips`,
      'animation clip',
      diagnostics,
    );
    const layerIds = new Set(profile.layers.map((layer) => layer.id));
    const poseIds = new Set(profile.poses.map((pose) => pose.id));
    const clipIds = new Set(profile.animationClips.map((clip) => clip.id));
    const roles = new Set(
      profile.layers.map((layer) => layer.role).filter((role): role is string => role !== null),
    );
    if (!poseIds.has(profile.defaultPoseId))
      diagnostics.push(
        diagnostic(
          `${profilePath}/defaultPoseId`,
          `Missing default pose '${profile.defaultPoseId}'.`,
        ),
      );
    profile.poses.forEach((pose, poseIndex) => {
      const posePath = `${profilePath}/poses/${poseIndex}`;
      validateUniqueIds(
        pose.layers.map((layer) => ({ id: layer.layerId })),
        `${posePath}/layers`,
        'pose layer',
        diagnostics,
      );
      pose.layers.forEach((layer, layerIndex) => {
        const path = `${posePath}/layers/${layerIndex}`;
        if (!layerIds.has(layer.layerId))
          diagnostics.push(diagnostic(`${path}/layerId`, `Missing layer '${layer.layerId}'.`));
        validateVisual(project, layer.visual, `${path}/visual`, diagnostics);
        validateMaterialApplication(
          project,
          layer.materialApplication,
          `${path}/materialApplication`,
          diagnostics,
        );
      });
    });
    profile.animationClips.forEach((clip, clipIndex) => {
      const clipPath = `${profilePath}/animationClips/${clipIndex}`;
      clip.frames.forEach((frame, frameIndex) => {
        const framePath = `${clipPath}/frames/${frameIndex}`;
        validateUniqueIds(
          frame.layers.map((layer) => ({ id: layer.layerId })),
          `${framePath}/layers`,
          'animation layer',
          diagnostics,
        );
        frame.layers.forEach((layer, layerIndex) => {
          const path = `${framePath}/layers/${layerIndex}`;
          if (!layerIds.has(layer.layerId))
            diagnostics.push(diagnostic(`${path}/layerId`, `Missing layer '${layer.layerId}'.`));
          if (layer.visual !== undefined)
            validateVisual(project, layer.visual, `${path}/visual`, diagnostics);
          if (layer.materialApplication !== undefined)
            validateMaterialApplication(
              project,
              layer.materialApplication,
              `${path}/materialApplication`,
              diagnostics,
            );
        });
      });
    });
    const validateAutomatic = (
      automatic: { clipId: string; role: string } | null,
      name: 'blink' | 'speaking',
    ) => {
      if (!automatic) return;
      if (!clipIds.has(automatic.clipId))
        diagnostics.push(
          diagnostic(
            `${profilePath}/automaticAnimations/${name}/clipId`,
            `Missing animation clip '${automatic.clipId}'.`,
          ),
        );
      if (!roles.has(automatic.role))
        diagnostics.push(
          diagnostic(
            `${profilePath}/automaticAnimations/${name}/role`,
            `No layer uses semantic role '${automatic.role}'.`,
          ),
        );
    };
    validateAutomatic(profile.automaticAnimations.blink, 'blink');
    validateAutomatic(profile.automaticAnimations.speaking, 'speaking');
  });
  validateOverrides(data.expressions, 'expressions');
  validateOverrides(data.appearances, 'appearances');

  data.gestures.forEach((gesture, gestureIndex) => {
    const gesturePath = `${base}/gestures/${gestureIndex}`;
    validateUniqueIds(
      gesture.profiles.map((profile) => ({ id: profile.profileId })),
      `${gesturePath}/profiles`,
      'gesture profile',
      diagnostics,
    );
    gesture.profiles.forEach((profileGesture, profileIndex) => {
      const path = `${gesturePath}/profiles/${profileIndex}`;
      const profile = data.profiles.find((candidate) => candidate.id === profileGesture.profileId);
      if (!profile) {
        diagnostics.push(
          diagnostic(`${path}/profileId`, `Missing profile '${profileGesture.profileId}'.`),
        );
        return;
      }
      if (profile.kind === 'model-3d') {
        if (!('clip' in profileGesture))
          diagnostics.push(diagnostic(path, 'Model gesture requires a model clip.'));
        else if (profileGesture.layerMask && !profile.layerMasks?.[profileGesture.layerMask])
          diagnostics.push(diagnostic(`${path}/layerMask`, 'Unknown model layer mask.'));
        validateUniqueIds(profileGesture.cues, `${path}/cues`, 'gesture cue', diagnostics);
        profileGesture.cues.forEach((cue, cueIndex) => {
          if (cue.kind === 'audio')
            validateAudioRef(project, cue.asset, `${path}/cues/${cueIndex}/asset`, diagnostics);
        });
        return;
      }
      if (!('clipId' in profileGesture)) {
        diagnostics.push(diagnostic(path, 'Layered gesture requires a layered clip ID.'));
        return;
      }
      if (!profile.animationClips.some((clip) => clip.id === profileGesture.clipId))
        diagnostics.push(
          diagnostic(`${path}/clipId`, `Missing animation clip '${profileGesture.clipId}'.`),
        );
      validateUniqueIds(profileGesture.cues, `${path}/cues`, 'gesture cue', diagnostics);
      const clip = profile.animationClips.find(
        (candidate) => candidate.id === profileGesture.clipId,
      );
      const duration =
        clip?.frames.reduce((sum, frame) => sum + frame.durationMs, 0) ?? Number.MAX_SAFE_INTEGER;
      profileGesture.cues.forEach((cue, cueIndex) => {
        if (cue.atMs > duration)
          diagnostics.push(
            diagnostic(
              `${path}/cues/${cueIndex}/atMs`,
              `Gesture cue occurs after animation clip '${profileGesture.clipId}' ends.`,
            ),
          );
        if (cue.kind === 'audio')
          validateAudioRef(project, cue.asset, `${path}/cues/${cueIndex}/asset`, diagnostics);
      });
    });
  });

  data.idles.forEach((idle, i) => {
    const path = `${base}/idles/${i}/profiles`;
    validateUniqueIds(
      (idle.profiles ?? []).map((p) => ({ id: p.profileId })),
      path,
      'idle profile',
      diagnostics,
    );
    idle.profiles?.forEach((mapping, j) => {
      const profile = data.profiles.find((p) => p.id === mapping.profileId);
      if (profile?.kind !== 'model-3d')
        diagnostics.push(
          diagnostic(`${path}/${j}/profileId`, 'Idle clip requires a Model profile.'),
        );
      else if (mapping.layerMask && !profile.layerMasks?.[mapping.layerMask])
        diagnostics.push(diagnostic(`${path}/${j}/layerMask`, 'Unknown model layer mask.'));
    });
  });
  const selectedProfile = data.profiles.find((profile) => profile.id === data.defaults.profileId);
  const selectedPose = selectedProfile?.poses.find(
    (pose) => pose.id === selectedProfile.defaultPoseId,
  );
  const hasVisual =
    selectedProfile?.kind === 'model-3d' ||
    (selectedPose && 'layers' in selectedPose && selectedPose.layers.some((layer) => layer.visual));
  if (selectedProfile && selectedPose && !hasVisual) {
    diagnostics.push(
      diagnostic(`${base}/preview`, 'Selected profile pose has no visual asset yet.', 'warning'),
    );
  }
  const location = data.initialWorldState.location;
  if (location.kind === 'room' && !project.rooms[location.room.$ref.id])
    diagnostics.push(
      diagnostic(
        `${base}/initialWorldState/location/room/$ref`,
        `Missing room '${location.room.$ref.id}'.`,
      ),
    );

  return diagnostics;
}

export function characterAssetRef(assetId: string): CharacterAssetRef {
  return { $ref: { collection: 'assets', id: assetId } };
}

export function characterMaterialRef(materialId: string): CharacterMaterialRef {
  return { $ref: { collection: 'materials', id: materialId } };
}
