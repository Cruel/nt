import { z } from 'zod';
import { entityIdSchema } from './project-schema/authoring-common';
import { modelBindingSchema } from './project-schema/authoring-assets';
import { stageDataSchema, spatialTransformSchema } from './project-schema/authoring-spatial';

const named = z.object({ name: z.string() });
const index = z.number().int().nonnegative();
const sourceRevision = z.string().regex(/^sha256:[0-9a-f]{64}$/u);

export const modelAssetInspectionSchema = z.object({
  ok: z.boolean(),
  diagnostics: z.array(
    z.object({
      code: z.string(),
      path: z.string(),
      message: z.string(),
      severity: z.enum(['error', 'warning', 'info']),
    }),
  ),
  model: z
    .object({
      sourceRevision,
      defaultScene: index.nullable(),
      animationOnly: z.boolean().optional(),
      humanoid: z
        .object({ bones: z.record(z.string(), index), restHipsHeight: z.number().finite() })
        .optional(),
      meta: z
        .object({
          name: z.string(),
          version: z.string(),
          authors: z.array(z.string()),
          licenseUrl: z.string(),
          copyrightInformation: z.string().optional(),
          contactInformation: z.string().optional(),
          references: z.array(z.string()).optional(),
          thirdPartyLicenses: z.string().optional(),
          avatarPermission: z.string().optional(),
          commercialUsage: z.string().optional(),
          creditNotation: z.string().optional(),
          modification: z.string().optional(),
          otherLicenseUrl: z.string().optional(),
          thumbnailImage: index.nullable().optional(),
          thumbnailDataUrl: z
            .string()
            .max(5592440)
            .regex(/^data:image\/(?:png|jpeg);base64,[A-Za-z0-9+/]+={0,2}$/u)
            .optional(),
          allowExcessivelyViolentUsage: z.boolean().optional(),
          allowExcessivelySexualUsage: z.boolean().optional(),
          allowPoliticalOrReligiousUsage: z.boolean().optional(),
          allowAntisocialOrHateUsage: z.boolean().optional(),
          allowRedistribution: z.boolean().optional(),
        })
        .passthrough()
        .optional(),
      expressions: z
        .array(
          named.extend({
            isBinary: z.boolean(),
            morphBindCount: index,
            morphBinds: z
              .array(z.object({ node: index, target: index, weight: z.number().finite() }))
              .optional(),
            colorBindCount: index,
            textureBindCount: index,
          }),
        )
        .optional(),
      lookAt: z
        .object({ type: z.enum(['bone', 'expression']) })
        .passthrough()
        .optional(),
      springBones: z
        .object({
          springCount: index,
          jointCount: index,
          colliderCount: index,
          colliderGroupCount: index,
          interactionCount: index,
        })
        .optional(),
      constraints: z
        .array(
          z.object({
            node: index,
            source: index,
            weight: z.number(),
            type: z.enum(['roll', 'aim', 'rotation']),
          }),
        )
        .optional(),
      vrmaClips: z
        .array(
          named.extend({
            durationSeconds: z.number().nonnegative(),
            hasBoneTracks: z.boolean(),
            expressions: z.array(named.extend({ keyCount: index, interpolation: z.string() })),
            lookAt: z.object({ keyCount: index, interpolation: z.string() }).optional(),
          }),
        )
        .optional(),
      scenes: z.array(named.extend({ roots: z.array(index) })),
      nodes: z.array(
        named.extend({
          children: z.array(index),
          mesh: index.nullable(),
          skin: index.nullable().optional(),
          morphWeights: z.array(z.number().finite()).optional(),
          textureMaterials: z.array(index),
          camera: index.nullable(),
          decomposable: z.boolean(),
          localMatrix: z.array(z.number().finite()).length(16).optional(),
          restTransform: spatialTransformSchema.optional(),
        }),
      ),
      clips: z.array(
        named.extend({
          durationSeconds: z.number().nonnegative(),
          morphChannels: z
            .array(
              z.object({
                node: index,
                target: index,
                interpolation: z.enum(['step', 'linear', 'cubic-spline']),
                keyCount: index,
              }),
            )
            .optional(),
          channels: z.array(
            z.object({
              node: index,
              path: z.enum(['translation', 'rotation', 'scale']),
              interpolation: z.enum(['step', 'linear', 'cubic-spline']),
              keyCount: index,
            }),
          ),
        }),
      ),
      cameras: z.array(named),
      skins: z
        .array(
          named.extend({
            joints: z.array(
              z.object({ node: index, inverseBindMatrix: z.array(z.number().finite()).length(16) }),
            ),
          }),
        )
        .optional(),
      meshes: z
        .array(
          z.object({
            morphTargets: z.array(
              named.extend({ defaultWeight: z.number().finite(), sparseDeltaCount: index }),
            ),
          }),
        )
        .optional(),
      materials: z.array(
        named.extend({
          alphaMode: z.string(),
          doubleSided: z.boolean(),
          unlit: z.boolean().optional(),
          mtoon: z
            .object({
              transparentWithZWrite: z.boolean(),
              renderQueueOffsetNumber: z.number().int(),
              textureSlots: z.record(z.string(), index),
              outlineMode: z.enum(['none', 'worldCoordinates', 'screenCoordinates']),
            })
            .optional(),
          metallicFactor: z.number().finite().optional(),
          roughnessFactor: z.number().finite().optional(),
          normalScale: z.number().finite().optional(),
          occlusionStrength: z.number().finite().optional(),
          emissiveFactor: z.tuple([z.number(), z.number(), z.number()]).optional(),
          baseColorTexture: z.object({ image: index }).passthrough().optional(),
          metallicRoughnessTexture: z.object({ image: index }).passthrough().optional(),
          normalTexture: z.object({ image: index }).passthrough().optional(),
          occlusionTexture: z.object({ image: index }).passthrough().optional(),
          emissiveTexture: z.object({ image: index }).passthrough().optional(),
        }),
      ),
      images: z.array(
        named.extend({
          mimeType: z.string(),
          dependency: z.string().nullable(),
          hasAlpha: z.boolean(),
          byteSize: index,
        }),
      ),
      dependencies: z.array(
        z.object({
          path: z.string(),
          contentHash: z.string(),
          byteSize: index,
        }),
      ),
      bindings: z.array(
        z.object({
          bindingKey: z.string(),
          resolvedIndex: index.optional(),
          resolvedMorphTargets: z.array(z.object({ node: index, target: index })).optional(),
          resolvedScene: index.nullable().optional(),
        }),
      ),
    })
    .optional(),
});

export type ModelAssetInspection = z.infer<typeof modelAssetInspectionSchema>;
export type ModelInspectionMetadata = NonNullable<ModelAssetInspection['model']>;

export const modelStageImportRequestSchema = z
  .object({
    assetId: entityIdSchema,
    stageId: entityIdSchema,
    label: z.string().min(1).max(256),
    sourceRevision,
    scene: z.string().optional(),
    sceneIndex: index.optional(),
    mode: z.enum(['top-level', 'whole-scene', 'selected']),
    selectedNodes: z.array(index).max(100000),
    excludedClips: z.array(index).max(100000),
    importCameras: z.boolean(),
    seedDefaultLights: z.boolean().optional(),
  })
  .strict();
export type ModelStageImportRequest = z.infer<typeof modelStageImportRequestSchema>;

const diagnosticSchema = modelAssetInspectionSchema.shape.diagnostics;
export const modelStageImportPlanSchema = z.discriminatedUnion('ok', [
  z.object({
    ok: z.literal(true),
    fields: z.object({
      normalizedStage: z.object({ id: entityIdSchema, label: z.string(), data: stageDataSchema }),
      sourceRevision,
      modelBindings: z.array(modelBindingSchema),
    }),
    cliDiagnostics: diagnosticSchema,
  }),
  z.object({ ok: z.literal(false), diagnostics: diagnosticSchema }),
]);
export type ModelStageImportPlan = z.infer<typeof modelStageImportPlanSchema>;

export const modelTextureExtractionRequestSchema = z
  .object({
    assetId: entityIdSchema,
    sourceRevision,
    material: index,
  })
  .strict();
export type ModelTextureExtractionRequest = z.infer<typeof modelTextureExtractionRequestSchema>;
