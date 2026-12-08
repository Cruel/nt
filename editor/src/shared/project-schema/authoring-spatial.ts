import { z } from 'zod';
import { nativeOperation } from './native-schema-operations';
import { entityIdSchema } from './authoring-common';
import {
  assetRefSchema,
  characterRefSchema,
  conditionSchema,
  compositionRefSchema,
  layoutRefSchema,
  roomRefSchema,
  stageRefSchema,
} from './authoring-flow';
import { visualSchema } from './authoring-animations';
import { materialApplicationSchema } from './authoring-material-applications';
import { hotspotHighlightSchema } from './authoring-hotspots';
import { motionTrackSchema } from './authoring-motion-tracks';
import { namedMessageKeySchema } from './authoring-localization';
import { withSchemaDocumentation } from './schema-documentation';
import {
  compositionSchemas,
  compositionSignalsSchema,
  compositionBindingsSchema,
  motionTrackRefSchema,
} from './authoring-composition-contract';

const finite = z.number().finite();
const positive = finite.positive();
const vec3 = z.tuple([finite, finite, finite]);
const size3 = z.tuple([positive, positive, positive]);
const reactiveTransformTarget = {
  property: z.enum(['position', 'rotationDeg', 'scale', 'pivot']),
  clock: z.enum(['gameplay', 'unscaled']).optional(),
};
const reactiveMaterialTarget = {
  property: z.literal('materialParameter'),
  parameter: z.string().min(1),
  clock: reactiveTransformTarget.clock,
};
const nonnegative = finite.nonnegative();
const reactiveFilters = <T extends z.ZodRawShape, A extends z.ZodType, B extends z.ZodType>(
  target: T,
  axisScale: A,
  amplitude: B,
) =>
  z.discriminatedUnion('type', [
    z
      .object({
        ...target,
        type: z.literal('pointer-parallax'),
        axisScale,
        maxOffset: positive,
        smoothTimeMs: nonnegative.optional(),
      })
      .strict(),
    z
      .object({
        ...target,
        type: z.literal('spring'),
        stiffness: positive,
        dampingRatio: positive,
        maxDisplacement: positive,
      })
      .strict(),
    z
      .object({
        ...target,
        type: z.literal('smooth-damp'),
        smoothTimeMs: positive,
        maxSpeed: positive.optional(),
      })
      .strict(),
    z
      .object({
        ...target,
        type: z.literal('noise-drift'),
        frequencyHz: positive,
        amplitude,
      })
      .strict(),
  ]);
export const reactiveDriverSchema = z.union([
  reactiveFilters(reactiveTransformTarget, vec3, z.tuple([nonnegative, nonnegative, nonnegative])),
  reactiveFilters(reactiveMaterialTarget, finite, nonnegative),
]);
const rect = z.object({ x: finite, y: finite, width: positive, height: positive }).strict();
export const spatialTransformSchema = z
  .object({
    position: vec3.optional(),
    rotationDeg: vec3.optional(),
    scale: vec3.optional(),
    pivot: vec3.optional(),
    billboard: z.enum(['none', 'y-axis', 'full']).optional(),
  })
  .strict();

export const spatialCameraSchema = z.discriminatedUnion('projection', [
  z
    .object({
      projection: z.literal('canvas-2d'),
      referenceSize: z.tuple([positive, positive]).optional(),
      zoom: positive.optional(),
      parallaxReferenceDistance: positive.optional(),
    })
    .strict(),
  z
    .object({
      projection: z.literal('orthographic-3d'),
      verticalSize: positive.optional(),
      near: finite.optional(),
      far: finite.optional(),
    })
    .strict(),
  z
    .object({
      projection: z.literal('perspective-3d'),
      fovDeg: positive.lt(180).optional(),
      near: positive.optional(),
      far: positive.optional(),
    })
    .strict(),
]);

const mesh = z
  .object({
    primitive: z.enum(['box', 'plane']),
    size: size3.optional(),
    texture: assetRefSchema.optional(),
    materialApplication: materialApplicationSchema.optional(),
    transparent: z.boolean().optional(),
  })
  .strict();
const inputTarget = z.discriminatedUnion('kind', [
  z
    .object({
      kind: z.literal('feature'),
      room: roomRefSchema,
      feature: entityIdSchema,
    })
    .strict(),
  z
    .object({
      kind: z.literal('exit'),
      room: roomRefSchema,
      exit: entityIdSchema,
    })
    .strict(),
]);
const inputRegion = z
  .object({
    shape: z.enum(['bounds', 'rect', 'box', 'polygon', 'normalized-rect']),
    rect: rect.optional(),
    polygon: z
      .array(z.tuple([finite.min(0).max(1), finite.min(0).max(1)]))
      .min(3)
      .max(128)
      .optional(),
    hitTolerance: finite.min(0).max(64).optional(),
    inputOrder: z.number().int().min(-2147483648).max(2147483647).optional(),
    minimum: vec3.optional(),
    maximum: vec3.optional(),
    alphaMask: assetRefSchema.optional(),
    alphaThreshold: finite.min(0).max(1).optional(),
    maskMode: z.enum(['alpha', 'alpha-or-luminance', 'indexed']).optional(),
    maskIndex: z.number().int().min(1).max(255).optional(),
    highlight: hotspotHighlightSchema.optional(),
    sampleVisualAlpha: z.boolean().optional(),
    target: inputTarget.optional(),
    signal: compositionSchemas.emission.optional(),
  })
  .strict();
export const stageNamedInputRegionSchema = inputRegion.extend({ id: entityIdSchema });
const layoutSurface = z
  .object({
    layout: layoutRefSchema,
    surface: entityIdSchema,
    materialApplication: materialApplicationSchema.optional(),
  })
  .strict();

const dropNodeAddressSchema = z
  .object({
    compositionInstances: z.array(z.array(entityIdSchema).min(1).max(128)).max(16),
    terminal: z.array(entityIdSchema).min(1).max(128),
  })
  .strict();

export const roomDropSurfaceClaimSchema = z
  .object({ slotId: entityIdSchema, node: dropNodeAddressSchema })
  .strict();

export const dropSurfaceSchemaFor = <T extends z.ZodType>(asset: T) => {
  const region = { bounds: rect, mask: asset.optional() };
  const uv = finite.min(0).max(1);
  const order = z.number().int().min(-2147483648).max(2147483647);
  return z.discriminatedUnion('kind', [
    z
      .object({
        kind: z.literal('canvas-region'),
        ...region,
        polygon: z
          .array(z.tuple([uv, uv]))
          .min(3)
          .max(128)
          .optional(),
        depthMask: z
          .object({
            image: asset,
            minScale: positive,
            maxScale: positive,
            painterOrder: z.tuple([order, order]).optional(),
            zpos: z.tuple([finite, finite]).optional(),
          })
          .strict()
          .optional(),
      })
      .strict(),
    z.object({ kind: z.literal('world-plane'), ...region }).strict(),
    z
      .object({
        kind: z.literal('world-slots'),
        slots: z
          .array(
            z.object({ anchor: dropNodeAddressSchema, radius: nonnegative.optional() }).strict(),
          )
          .min(1),
      })
      .strict(),
  ]);
};

export const stageTextSchema = withSchemaDocumentation(
  z
    .object({
      content: z
        .object({
          markup: z.enum(['plain', 'active-text']),
          source: z.discriminatedUnion('kind', [
            z.object({ kind: z.literal('inline'), text: z.string() }).strict(),
            z.object({ kind: z.literal('localized'), key: namedMessageKeySchema }).strict(),
          ]),
        })
        .strict(),
      style: entityIdSchema.optional(),
      bounds: rect,
      alignment: z.enum(['start', 'center', 'end']).optional(),
      wrap: z.enum(['none', 'word', 'character']).optional(),
      reveal: finite.min(0).max(1).optional(),
      revealFeatherGlyphs: positive.optional(),
      pixelsPerMeter: positive.optional(),
    })
    .strict(),
  {
    notes: [
      'ActiveText accepts only static formatting and Material spans. See technical/ACTIVE_TEXT.md. Dialogue pacing and object links are invalid.',
    ],
  },
);

export const spatialGridMeshSchema = z
  .object({ columns: z.number().int().min(1).max(65535), rows: z.number().int().min(1).max(65535) })
  .strict();

const nodeFields = z
  .object({
    id: entityIdSchema,
    transform: spatialTransformSchema.optional(),
    visible: z.boolean().optional(),
    bounds: rect.optional(),
    zpos: finite.optional(),
    zzoom: z.boolean().optional(),
    flatten: z.boolean().optional(),
    gridMesh: spatialGridMeshSchema.optional(),
    flattenMaterialApplication: materialApplicationSchema.optional(),
    visual: visualSchema.optional(),
    materialApplication: materialApplicationSchema.optional(),
    mesh: mesh.optional(),
    camera: spatialCameraSchema.optional(),
    inputRegion: inputRegion.optional(),
    inputRegions: z.array(stageNamedInputRegionSchema).max(128).optional(),
    layoutSurface: layoutSurface.optional(),
    dropSurface: dropSurfaceSchemaFor(assetRefSchema).optional(),
    text: stageTextSchema.optional(),
    composition: compositionRefSchema.optional(),
    inputs: compositionSchemas.values.optional(),
    bindings: compositionBindingsSchema.optional(),
    motion: z
      .object({
        track: motionTrackRefSchema,
        playbackRate: positive.max(64).optional(),
        enabled: z.boolean().optional(),
      })
      .strict()
      .optional(),
    reactiveDrivers: z.array(reactiveDriverSchema).max(64).optional(),
  })
  .strict();
export type StageNodeData = z.infer<typeof nodeFields> & { children?: StageNodeData[] };
export const stageNodeSchema: z.ZodType<StageNodeData> = z
  .lazy(() =>
    nativeOperation(
      'spatial.camera-id',
      nodeFields
        .extend({ children: z.array(stageNodeSchema).optional() })
        .refine((node) => node.camera === undefined || node.id !== 'inherit', {
          path: ['id'],
          message: "Camera node ID 'inherit' is reserved for Room mount policy",
        }),
    ),
  )
  .meta({ title: 'StageNode' });

const cameraAddress = z
  .object({
    compositionInstances: z.array(z.array(entityIdSchema).min(1)),
    terminal: z.array(entityIdSchema).min(1),
  })
  .strict();
export const spatialOutputSchema = z
  .object({
    camera: cameraAddress,
    target: z.discriminatedUnion('kind', [
      z
        .object({
          kind: z.literal('viewport'),
          bounds: rect.optional(),
          admitsInput: z.boolean().optional(),
          visible: z.boolean().optional(),
        })
        .strict(),
      z.object({ kind: z.literal('surface'), surface: entityIdSchema }).strict(),
    ]),
  })
  .strict();

export const stageDataSchema = z
  .object({
    kind: z.literal('stage'),
    space: z.enum(['canvas-2d', 'world-3d']),
    continuity: z.enum(['room-local', 'continuous']).optional(),
    cast: z
      .array(
        z
          .object({
            id: entityIdSchema,
            node: z.array(entityIdSchema).min(1).max(128),
            character: characterRefSchema,
            condition: conditionSchema,
            visible: z.boolean().optional(),
          })
          .strict(),
      )
      .optional(),
    nodes: z.array(stageNodeSchema),
    outputs: z.array(spatialOutputSchema).optional(),
    motionTracks: z.array(motionTrackSchema).optional(),
  })
  .strict();

export const compositionDataSchema = z
  .object({
    kind: z.literal('composition'),
    nodes: z.array(stageNodeSchema),
    motionTracks: z.array(motionTrackSchema).optional(),
    inputs: compositionSchemas.inputs.optional(),
    signals: compositionSignalsSchema.optional(),
  })
  .strict();

export const roomStageMountSchema = z
  .object({
    slotId: entityIdSchema,
    stage: stageRefSchema,
    camera: entityIdSchema.optional(),
    slotClaims: z
      .array(
        z
          .object({
            node: z.array(entityIdSchema).min(1).max(128),
            placementId: entityIdSchema,
            group: entityIdSchema.optional(),
          })
          .strict(),
      )
      .optional(),
    signalBindings: z
      .array(
        z
          .object({
            instance: z
              .object({
                compositionInstances: z.array(z.array(entityIdSchema).min(1).max(128)).max(16),
                terminal: z.array(entityIdSchema).min(1).max(128),
              })
              .strict(),
            signalId: z
              .string()
              .min(1)
              .regex(/^[^./~]+$/u),
            target: z.discriminatedUnion('kind', [
              z.object({ kind: z.literal('feature'), id: entityIdSchema }).strict(),
              z.object({ kind: z.literal('exit'), id: entityIdSchema }).strict(),
            ]),
          })
          .strict(),
      )
      .optional(),
  })
  .strict();

export type StageData = z.infer<typeof stageDataSchema>;
export type CompositionData = z.infer<typeof compositionDataSchema>;

export function defaultStageData(space: StageData['space'] = 'canvas-2d'): StageData {
  return {
    kind: 'stage',
    space,
    nodes: [
      space === 'world-3d'
        ? {
            id: 'camera',
            transform: { position: [0, 0, 4] },
            camera: { projection: 'perspective-3d', fovDeg: 50, near: 0.1, far: 100 },
          }
        : { id: 'camera', camera: { projection: 'canvas-2d', referenceSize: [1920, 1080] } },
    ],
    outputs: [
      { camera: { compositionInstances: [], terminal: ['camera'] }, target: { kind: 'viewport' } },
    ],
  };
}

export function defaultCompositionData(): CompositionData {
  return { kind: 'composition', nodes: [] };
}
