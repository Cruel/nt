import { z } from 'zod';
import { assetRecordSchema } from './authoring-asset-record';
export { assetRecordSchema } from './authoring-asset-record';
import { animationDataSchema } from './authoring-animations';
import { archetypeDataSchema, archetypeRefSchema } from './authoring-archetypes';
import { entityIdSchema, jsonValueSchema } from './authoring-common';
import { narrativeRefsField } from './authoring-narrative-references';
import { characterDataSchema } from './authoring-characters';
import { interactableDataSchema } from './authoring-interactables';
import { interactionDataSchema } from './authoring-interactions';
import { dialogueDataSchema } from './authoring-dialogues';
import { layoutDataSchema } from './authoring-layouts';
import { materialDataSchema } from './authoring-materials';
import { mapDataSchema } from './authoring-maps';
import { ownerDefaultPropertiesSchema, ownerLocalPropertiesSchema } from './authoring-properties';
import { roomDataSchema } from './authoring-rooms';
import { compositionDataSchema, stageDataSchema } from './authoring-spatial';
import { motionTrackDataSchema } from './authoring-motion-tracks';
import { sceneDataSchema } from './authoring-scenes';
import { scriptModuleDataSchema } from './authoring-script-modules';
import { testDataSchema } from './authoring-tests';
import { variableDataSchema } from './authoring-variables';
import { verbDataSchema } from './authoring-verbs';

const recordIdentityShape = {
  ...narrativeRefsField,
  id: entityIdSchema,
  label: z.string().min(1, 'Record label is required.'),
  description: z.string().optional(),
};

const propertyRecordShape = {
  archetype: archetypeRefSchema.nullable().optional(),
  archetypeOverrides: z.record(z.string(), jsonValueSchema).optional(),
  traits: z.array(entityIdSchema).optional(),
};

function recordSchema<Data extends z.ZodType>(data: Data) {
  return z.object({ ...recordIdentityShape, data }).strict();
}

function ownerLocalPropertyRecordSchema<Data extends z.ZodType>(data: Data) {
  return z
    .object({
      ...recordIdentityShape,
      ...propertyRecordShape,
      localProperties: ownerLocalPropertiesSchema.optional(),
      data,
    })
    .strict();
}

function ownerDefaultPropertyRecordSchema<Data extends z.ZodType>(data: Data) {
  return z
    .object({
      ...recordIdentityShape,
      ...propertyRecordShape,
      defaultProperties: ownerDefaultPropertiesSchema.optional(),
      data,
    })
    .strict();
}

export const variableRecordSchema = recordSchema(variableDataSchema);
export const animationRecordSchema = recordSchema(animationDataSchema).extend({
  import: z
    .object({
      format: z.enum(['image-sequence', 'gif', 'apng']),
      sources: z
        .array(
          z
            .object({
              path: z.string().min(1),
              contentHash: z.string().min(1),
              originalName: z.string().min(1),
            })
            .strict(),
        )
        .min(1),
      frameDurationMs: z.number().int().positive(),
      importedAt: z.string().min(1),
    })
    .strict()
    .optional(),
});
export const materialRecordSchema = recordSchema(materialDataSchema.strict());
export const layoutRecordSchema = recordSchema(layoutDataSchema.strict());
export const archetypeRecordSchema = recordSchema(archetypeDataSchema);
export const characterRecordSchema = ownerLocalPropertyRecordSchema(characterDataSchema);
export const roomRecordSchema = ownerLocalPropertyRecordSchema(roomDataSchema.strict());
export const stageRecordSchema = recordSchema(stageDataSchema);
export const compositionRecordSchema = recordSchema(compositionDataSchema);
export const motionTrackRecordSchema = recordSchema(motionTrackDataSchema);
export const interactableRecordSchema = ownerDefaultPropertyRecordSchema(
  interactableDataSchema.strict(),
);
export const verbRecordSchema = recordSchema(verbDataSchema);
export const interactionRecordSchema = recordSchema(interactionDataSchema);
export const dialogueRecordSchema = recordSchema(dialogueDataSchema);
export const sceneRecordSchema = recordSchema(sceneDataSchema);
export const mapRecordSchema = recordSchema(mapDataSchema);
export const scriptRecordSchema = recordSchema(scriptModuleDataSchema);
export const testRecordSchema = recordSchema(testDataSchema.strict());

export const authoringRecordSchemas = {
  assets: assetRecordSchema,
  animations: animationRecordSchema,
  variables: variableRecordSchema,
  materials: materialRecordSchema,
  layouts: layoutRecordSchema,
  archetypes: archetypeRecordSchema,
  characters: characterRecordSchema,
  rooms: roomRecordSchema,
  stages: stageRecordSchema,
  compositions: compositionRecordSchema,
  'motion-tracks': motionTrackRecordSchema,
  interactables: interactableRecordSchema,
  verbs: verbRecordSchema,
  interactions: interactionRecordSchema,
  dialogues: dialogueRecordSchema,
  scenes: sceneRecordSchema,
  maps: mapRecordSchema,
  scripts: scriptRecordSchema,
  tests: testRecordSchema,
} as const;

export const authoringCollectionSchemas = {
  assets: z.record(entityIdSchema, authoringRecordSchemas.assets),
  animations: z.record(entityIdSchema, authoringRecordSchemas.animations),
  variables: z.record(entityIdSchema, authoringRecordSchemas.variables),
  materials: z.record(entityIdSchema, authoringRecordSchemas.materials),
  layouts: z.record(entityIdSchema, authoringRecordSchemas.layouts),
  archetypes: z.record(entityIdSchema, authoringRecordSchemas.archetypes),
  characters: z.record(entityIdSchema, authoringRecordSchemas.characters),
  rooms: z.record(entityIdSchema, authoringRecordSchemas.rooms),
  stages: z.record(entityIdSchema, authoringRecordSchemas.stages),
  compositions: z.record(entityIdSchema, authoringRecordSchemas.compositions),
  'motion-tracks': z.record(entityIdSchema, authoringRecordSchemas['motion-tracks']),
  interactables: z.record(entityIdSchema, authoringRecordSchemas.interactables),
  verbs: z.record(entityIdSchema, authoringRecordSchemas.verbs),
  interactions: z.record(entityIdSchema, authoringRecordSchemas.interactions),
  dialogues: z.record(entityIdSchema, authoringRecordSchemas.dialogues),
  scenes: z.record(entityIdSchema, authoringRecordSchemas.scenes),
  maps: z.record(entityIdSchema, authoringRecordSchemas.maps),
  scripts: z.record(entityIdSchema, authoringRecordSchemas.scripts),
  tests: z.record(entityIdSchema, authoringRecordSchemas.tests),
} as const;

export type AssetAuthoringRecord = z.infer<typeof assetRecordSchema>;
export type AnimationAuthoringRecord = z.infer<typeof animationRecordSchema>;
export type VariableAuthoringRecord = z.infer<typeof variableRecordSchema>;
export type MaterialAuthoringRecord = z.infer<typeof materialRecordSchema>;
export type LayoutAuthoringRecord = z.infer<typeof layoutRecordSchema>;
export type ArchetypeAuthoringRecord = z.infer<typeof archetypeRecordSchema>;
export type CharacterAuthoringRecord = z.infer<typeof characterRecordSchema>;
export type RoomAuthoringRecord = z.infer<typeof roomRecordSchema>;
export type StageAuthoringRecord = z.infer<typeof stageRecordSchema>;
export type CompositionAuthoringRecord = z.infer<typeof compositionRecordSchema>;
export type MotionTrackAuthoringRecord = z.infer<typeof motionTrackRecordSchema>;
export type InteractableAuthoringRecord = z.infer<typeof interactableRecordSchema>;
export type VerbAuthoringRecord = z.infer<typeof verbRecordSchema>;
export type InteractionAuthoringRecord = z.infer<typeof interactionRecordSchema>;
export type DialogueAuthoringRecord = z.infer<typeof dialogueRecordSchema>;
export type SceneAuthoringRecord = z.infer<typeof sceneRecordSchema>;
export type MapAuthoringRecord = z.infer<typeof mapRecordSchema>;
export type ScriptAuthoringRecord = z.infer<typeof scriptRecordSchema>;
export type TestAuthoringRecord = z.infer<typeof testRecordSchema>;

export type AuthoringRecord =
  | AssetAuthoringRecord
  | AnimationAuthoringRecord
  | VariableAuthoringRecord
  | MaterialAuthoringRecord
  | LayoutAuthoringRecord
  | ArchetypeAuthoringRecord
  | CharacterAuthoringRecord
  | RoomAuthoringRecord
  | StageAuthoringRecord
  | CompositionAuthoringRecord
  | MotionTrackAuthoringRecord
  | InteractableAuthoringRecord
  | VerbAuthoringRecord
  | InteractionAuthoringRecord
  | DialogueAuthoringRecord
  | SceneAuthoringRecord
  | MapAuthoringRecord
  | ScriptAuthoringRecord
  | TestAuthoringRecord;
