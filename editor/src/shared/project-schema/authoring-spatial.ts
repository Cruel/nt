import { stageNodeGridMeshRules } from './stage-node-attachment-registry.generated';
import {
  attachmentViolations,
  billboardViolation,
  deformationRules,
  deformationViolation,
  gridMeshViolation,
  blendModeViolation,
  canvasBoundsViolations,
  blurViolation,
  maximumBlurRadius,
  stageBlendModes,
  resolveStageParameter,
  resolveStageParameterPath,
  stageParameterAccepts,
  stageParameters,
  stageParameterPaths,
  emissionAllowed,
  emissionRules,
  visualMaskRules,
  visualMaskViolation,
} from './stage-node-attachments';
import { z } from 'zod';
import { humanoidBoneNames } from './humanoid-bones';
import { nativeOperation } from './native-schema-operations';
import { entityIdSchema } from './authoring-common';
import {
  assetRefSchema,
  animationRefSchema,
  materialRefSchema,
  scriptRefSchema,
  characterRefSchema,
  conditionSchema,
  interactableInstanceRefSchema,
  textContentSchema,
  compositionRefSchema,
  layoutRefSchema,
  roomRefSchema,
  stageRefSchema,
  stageMotionTrackRefSchema,
} from './authoring-flow';
import { visualSchema } from './authoring-animations';
import {
  MAX_SIMULATION_ATTACHMENTS,
  materialApplicationSchema,
  stageMaterialApplicationSchema,
} from './authoring-material-applications';
import { modelTextureChannelsSchema } from './authoring-assets';
import { audioSourceSchemaFor } from './authoring-audio';
import {
  colliderViolations,
  collidersSchema,
  hasPitchOrRoll,
  type ColliderData,
} from './stage-colliders';
import { hotspotHighlightSchema, imageNormalizedRectSchema } from './authoring-hotspots';
import { cursorTargetSchema } from './authoring-cursor-vocabulary';
import { motionTrackSchema } from './authoring-motion-tracks';
import { namedMessageKeySchema } from './authoring-localization';
import { withSchemaDocumentation } from './schema-documentation';
import {
  compositionSchemas,
  compositionInputTypeSchema,
  compositionSignalsSchema,
  compositionSurfacesSchema,
  compositionBindingsSchema,
} from './authoring-composition-contract';

const finite = z.number().finite();
const positive = finite.positive();
const rect = z.object({ x: finite, y: finite, width: positive, height: positive }).strict();
const pointerBrushSchema = z
  .object({
    interactionBounds: rect.optional().describe('Node-local XY bounds, at z = 0 in World3D.'),
    radius: positive
      .max(1)
      .optional()
      .describe('UV radius of a Simulation impulse. Defaults to 0.08.'),
    strength: finite.min(-1).max(1).optional().describe('Impulse strength. Defaults to 0.05.'),
  })
  .strict();
export function stageNodeHasPointerBounds(
  space: string | undefined,
  node: {
    mesh?: { primitive?: string };
    flatten?: boolean;
    flattenBounds?: unknown;
    visual?: unknown;
    visualColor?: unknown;
    visualOutput?: unknown;
    materialApplication?: unknown;
    sourceUv?: unknown;
    bindings?: Record<string, unknown>;
  },
): boolean {
  return (
    (space !== 'canvas-2d' && node.mesh?.primitive === 'plane') ||
    (space !== 'world-3d' &&
      Boolean(
        (node.flatten && node.flattenBounds) ||
        node.visual ||
        node.visualColor ||
        node.visualOutput ||
        node.materialApplication ||
        node.sourceUv ||
        node.bindings?.['visual.source'] ||
        node.bindings?.['visual.tint'],
      ))
  );
}
const vec2 = z.tuple([finite, finite]);
const vec3 = z.tuple([finite, finite, finite]);
const size3 = z.tuple([positive, positive, positive]);
const reactiveProperties = ['position', 'rotationDeg', 'scale', 'pivot'] as const;
const reactiveTransformTarget = {
  property: z.enum(reactiveProperties),
  clock: z.enum(['gameplay', 'unscaled']).optional(),
};
const reactiveMaterialTarget = {
  property: z.literal('materialParameter'),
  parameter: z.string().min(1),
  clock: reactiveTransformTarget.clock,
};
const reactiveStageScalarPaths = stageParameterPaths('reactive-driver').filter((path) => {
  const found = resolveStageParameterPath(path, 'reactive-driver');
  return typeof found !== 'string' && found.type === 'number';
});
const reactiveStageVectorPaths = stageParameterPaths('reactive-driver').filter((path) => {
  const found = resolveStageParameterPath(path, 'reactive-driver');
  return typeof found !== 'string' && found.type === 'vector2';
});
const reactiveStageScalarTarget = {
  property: z.literal('stageParameter'),
  parameter: z.enum(reactiveStageScalarPaths as [string, ...string[]]),
  clock: reactiveTransformTarget.clock,
};
const reactiveStageVectorTarget = {
  property: z.literal('stageParameter'),
  parameter: z.enum(reactiveStageVectorPaths as [string, ...string[]]),
  clock: reactiveTransformTarget.clock,
};
const springImpulseFields = {
  kind: z.literal('spring'),
  driverIndex: z.number().int().min(1).max(64).optional(),
};
const springStageChannel = (paths: string[]) =>
  z
    .object({
      property: z.literal('stageParameter'),
      parameter: z.enum(paths as [string, ...string[]]),
    })
    .strict();
export const stageImpulseSchema = z.union([
  z
    .object({
      kind: z.literal('simulation'),
      u: finite.min(0).max(1),
      v: finite.min(0).max(1),
      radius: positive.max(1),
      strength: finite.min(-1).max(1),
      dirX: finite.optional(),
      dirY: finite.optional(),
      dirZ: finite.optional(),
      flags: finite.optional(),
    })
    .strict(),
  z
    .object({
      ...springImpulseFields,
      channel: z.object({ property: z.enum(reactiveProperties) }).strict(),
      velocity: vec3,
    })
    .strict(),
  z
    .object({
      ...springImpulseFields,
      channel: springStageChannel(reactiveStageVectorPaths),
      velocity: vec2,
    })
    .strict(),
  z
    .object({
      ...springImpulseFields,
      channel: z.union([
        z
          .object({ property: z.literal('materialParameter'), parameter: z.string().min(1) })
          .strict(),
        springStageChannel(reactiveStageScalarPaths),
      ]),
      velocity: finite,
    })
    .strict(),
]);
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
        pointerBrush: pointerBrushSchema.optional(),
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
    z
      .object({
        ...target,
        type: z.literal('speech-reactive'),
        source: z.enum(['auto', 'voice', 'text']).optional(),
        speaker: entityIdSchema.nullable().optional(),
        threshold: finite.min(0).max(0.95).optional(),
        gain: positive.max(16).optional(),
        attackMs: nonnegative.max(1000).optional(),
        releaseMs: nonnegative.max(2000).optional(),
        amplitude: axisScale,
      })
      .strict(),
  ]);
export const reactiveDriverSchema = z.union([
  reactiveFilters(reactiveTransformTarget, vec3, z.tuple([nonnegative, nonnegative, nonnegative])),
  reactiveFilters(reactiveMaterialTarget, finite, nonnegative),
  reactiveFilters(reactiveStageScalarTarget, finite, nonnegative),
  reactiveFilters(reactiveStageVectorTarget, vec2, z.tuple([nonnegative, nonnegative])),
]);
export const spatialVisualColorSchema = z
  .string()
  .regex(/^#(?:[0-9a-fA-F]{3}|[0-9a-fA-F]{6}|[0-9a-fA-F]{8})$/u);
export const spatialToneMappingSchema = z.enum(['aces', 'reinhard', 'none']);
export const spatialColorPipelineSchema = z.enum(['sdr', 'hdr']);

export function defaultStageToneMapping(space: StageData['space']) {
  return space === 'canvas-2d' ? 'none' : 'aces';
}

export function stageHasHdrOutput(
  outputs: readonly { colorPipeline?: string }[] | undefined,
): boolean {
  return outputs?.some((output) => output.colorPipeline === 'hdr') ?? false;
}
export const spatialLightPatchSchema = nativeOperation(
  'spatial.light-patch',
  z
    .object({
      enabled: z.boolean().optional(),
      color: spatialVisualColorSchema.optional(),
      groundColor: spatialVisualColorSchema.optional(),
      intensity: nonnegative.optional(),
      range: positive.optional(),
      innerConeAngleDeg: nonnegative.lt(90).optional(),
      outerConeAngleDeg: nonnegative.lt(90).optional(),
    })
    .strict()
    .superRefine((patch, ctx) => {
      if (
        patch.innerConeAngleDeg !== undefined &&
        patch.outerConeAngleDeg !== undefined &&
        patch.innerConeAngleDeg > patch.outerConeAngleDeg
      )
        ctx.addIssue({
          code: 'custom',
          path: ['innerConeAngleDeg'],
          message: 'Inner cone must not exceed outer cone.',
        });
    }),
);
/** Sparse values keyed by canonical parameter path. An empty patch clears saved overrides. */
export const stageParameterPatchSchema = nativeOperation(
  'spatial.parameter-patch',
  z
    .object(
      Object.fromEntries(
        stageParameterPaths('scene').map((path) => {
          const found = resolveStageParameterPath(path, 'scene');
          if (typeof found === 'string') throw new Error(`Stage parameter ${path}: ${found}`);
          return [path, { number: finite, vector2: vec2, rgb: vec3 }[found.type].optional()];
        }),
      ),
    )
    .strict()
    .superRefine((patch, ctx) => {
      for (const [path, value] of Object.entries(patch)) {
        const found = resolveStageParameterPath(path, 'scene');
        if (
          value !== undefined &&
          typeof found !== 'string' &&
          !stageParameterAccepts(found, value)
        )
          ctx.addIssue({ code: 'custom', path: [path], message: 'Value is outside its domain.' });
      }
    }),
);
const lightCommon = {
  enabled: z.boolean().optional(),
  intensity: nonnegative.optional(),
};
const lightColor = { color: spatialVisualColorSchema.optional() };
const lightShadow = {
  castShadows: z.boolean().optional(),
  shadowNear: positive.optional(),
  shadowResolution: z.union([z.literal(512), z.literal(1024), z.literal(2048)]).optional(),
  shadowBias: nonnegative.optional(),
  shadowNormalBias: nonnegative.optional(),
};
// Shows a surface produced by a Stage output. `mount` names a sibling Stage Mount Slot of the
// same Room, Session or Scene; without it the producer is this Stage mount.
export const stageSurfaceSourceSchema = z
  .object({
    surface: entityIdSchema,
    mount: entityIdSchema.optional(),
    flipX: z.boolean().optional(),
    flipY: z.boolean().optional(),
  })
  .strict();
function stageParameter(
  attachment: string,
  behavior: string | undefined,
  parameter: string,
  influence?: string,
) {
  const found = resolveStageParameter({ attachment, behavior, influence, parameter }, 'authored');
  if (typeof found === 'string') throw new Error(`Stage parameter ${parameter}: ${found}`);
  return found;
}
function parameterComponent(
  attachment: string,
  behavior: string | undefined,
  parameter: string,
  influence?: string,
) {
  const { minimum, exclusiveMinimum, maximum } = stageParameter(
    attachment,
    behavior,
    parameter,
    influence,
  ).domain;
  let schema = finite;
  if (minimum !== undefined) schema = schema.min(minimum);
  if (exclusiveMinimum !== undefined) schema = schema.gt(exclusiveMinimum);
  return maximum === undefined ? schema : schema.max(maximum);
}
const maskNumber = (parameter: string) =>
  parameterComponent('compositing', undefined, `mask.${parameter}`).optional();
const maskPair = (parameter: string) => {
  const component = parameterComponent('compositing', undefined, `mask.${parameter}`);
  return z.tuple([component, component]).optional();
};
const behaviorNumber = (behavior: string, parameter: string) =>
  parameterComponent('deformation', behavior, parameter).optional();
const behaviorPair = (behavior: string, parameter: string) => {
  const component = parameterComponent('deformation', behavior, parameter);
  return z.tuple([component, component]).optional();
};
const displacementChannel = z.enum(deformationRules.displacement.channels);
const rippleCenterMode = z.enum(deformationRules.ripple.centerModes).optional();
const deformationClock = z.enum(deformationRules.clocks).optional();
const influenceSchemaFor = <T extends z.ZodType>(asset: T) =>
  z
    .object({
      image: asset,
      channel: z.enum(deformationRules.influence.channels).optional(),
    })
    .strict()
    .optional();
const transformSlot = (influence: string) => {
  const component = (parameter: string) =>
    parameterComponent('deformation', 'weightedTransform', parameter, influence);
  const pair = (parameter: string) =>
    z.tuple([component(parameter), component(parameter)]).optional();
  return z
    .object({
      pivot: pair('pivot'),
      translation: pair('translation'),
      scale: pair('scale'),
      rotation: component('rotation').optional(),
    })
    .strict()
    .optional();
};
export const stageAudioSourceSchemaFor = <T extends z.ZodType>(asset: T) =>
  audioSourceSchemaFor(
    asset,
    parameterComponent('audioSource', undefined, 'gain'),
    parameterComponent('audioSource', undefined, 'pitch'),
  );

const boundedInteger = (minimum: number, maximum: number) =>
  z.number().int().min(minimum).max(maximum);
// Shared by every attachment that steps GPU state at a fixed rate.
const fixedStepFields = {
  fixedFps: boundedInteger(15, 120).optional().describe('Steps per second. Defaults to 60.'),
  maxSubsteps: boundedInteger(1, 8)
    .optional()
    .describe('Most steps in one frame. Later time is dropped. Defaults to 4.'),
  seed: boundedInteger(0, 4294967295).optional().describe('Defaults to 0.'),
  prewarmSteps: boundedInteger(0, 240)
    .optional()
    .describe('Steps that run before the Node is first shown. Defaults to 0.'),
  pausePolicy: z
    .enum(['gameplay', 'unscaled'])
    .optional()
    .describe('gameplay, the default, stops with gameplay pause. unscaled keeps running.'),
};

export const MAX_PARTICLES = 65536;
export const MAX_PARTICLE_RATE = 1_000_000;
export const particleEmitterSchemaFor = <T extends z.ZodType>(material: T) =>
  z
    .object({
      processMaterial: material.describe(
        'Material whose role is particle-process. It spawns and moves the particles.',
      ),
      drawMaterial: material.describe(
        'Material whose role is particle-draw. It draws one quad per particle.',
      ),
      maxParticles: boundedInteger(1, MAX_PARTICLES)
        .optional()
        .describe('New particles replace the oldest ones beyond this count. Defaults to 1024.'),
      emitting: z.boolean().optional().describe('Defaults to true.'),
      oneShot: z
        .boolean()
        .optional()
        .describe('Emits burstCount particles once instead of following rate. Defaults to false.'),
      burstCount: boundedInteger(1, MAX_PARTICLES)
        .optional()
        .describe('Particles per burst, up to maxParticles, which is also the default.'),
      rate: z
        .number()
        .min(0)
        .max(MAX_PARTICLE_RATE)
        .optional()
        .describe('Particles per second. Defaults to 60.'),
      rateScale: parameterComponent('particleEmitter', undefined, 'rateScale')
        .optional()
        .describe('Multiplies rate in [0, 16]. Defaults to 1.'),
      speedScale: parameterComponent('particleEmitter', undefined, 'speedScale')
        .optional()
        .describe('Multiplies simulation step delta in [0, 16]. Defaults to 1.'),
      localSpace: z
        .boolean()
        .optional()
        .describe('false leaves emitted particles in place when the Node moves. Defaults to true.'),
      ...fixedStepFields,
      pointerBrush: pointerBrushSchema.optional(),
    })
    .strict();

export const simulationSurfaceSchemaFor = <T extends z.ZodType>(material: T) =>
  z
    .object({
      material: material.describe('Material whose role is simulation. It runs once per step.'),
      resolution: z
        .object({ width: boundedInteger(16, 1024), height: boundedInteger(16, 1024) })
        .strict(),
      attachmentCount: boundedInteger(1, MAX_SIMULATION_ATTACHMENTS)
        .optional()
        .describe('Defaults to 1.'),
      ...fixedStepFields,
      pointerBrush: pointerBrushSchema.optional(),
      timeScale: parameterComponent('simulationSurface', undefined, 'timeScale')
        .optional()
        .describe('0 freezes the field without clearing it. Defaults to 1.'),
    })
    .strict();

export const deformationSchemaFor = <T extends z.ZodType>(asset: T) =>
  z.discriminatedUnion('kind', [
    z
      .object({
        kind: z.literal('sway'),
        direction: behaviorPair('sway', 'direction'),
        amplitude: behaviorNumber('sway', 'amplitude'),
        frequency: behaviorNumber('sway', 'frequency'),
        phase: behaviorNumber('sway', 'phase'),
        tilt: behaviorNumber('sway', 'tilt'),
        anchor: behaviorPair('sway', 'anchor'),
        clock: deformationClock,
        influence: influenceSchemaFor(asset),
      })
      .strict(),
    z
      .object({
        kind: z.literal('weightedTransform'),
        influence: z.object({ image: asset }).strict(),
        r: transformSlot('r'),
        g: transformSlot('g'),
        b: transformSlot('b'),
        a: transformSlot('a'),
      })
      .strict(),
    z
      .object({
        kind: z.literal('bend'),
        axis: behaviorPair('bend', 'axis'),
        pivot: behaviorPair('bend', 'pivot'),
        angle: behaviorNumber('bend', 'angle'),
        falloff: behaviorNumber('bend', 'falloff'),
        tilt: behaviorNumber('bend', 'tilt'),
        influence: influenceSchemaFor(asset),
      })
      .strict(),
    z
      .object({
        kind: z.literal('wave'),
        direction: behaviorPair('wave', 'direction'),
        amplitude: behaviorNumber('wave', 'amplitude'),
        wavelength: behaviorNumber('wave', 'wavelength'),
        speed: behaviorNumber('wave', 'speed'),
        phase: behaviorNumber('wave', 'phase'),
        tilt: behaviorNumber('wave', 'tilt'),
        clock: deformationClock,
        influence: influenceSchemaFor(asset),
      })
      .strict(),
    z
      .object({
        kind: z.literal('expand'),
        pivot: behaviorPair('expand', 'pivot'),
        scale: behaviorPair('expand', 'scale'),
        strength: behaviorNumber('expand', 'strength'),
        influence: influenceSchemaFor(asset),
      })
      .strict(),
    z
      .object({
        kind: z.literal('displacementMap'),
        influence: z.object({ image: asset }).strict(),
        // The signed color that moves x, y and z.
        channels: z
          .tuple([displacementChannel, displacementChannel, displacementChannel])
          .optional(),
        alphaInfluence: z.boolean().optional(),
        amplitude: behaviorPair('displacementMap', 'amplitude'),
        depth: behaviorNumber('displacementMap', 'depth'),
        uvOffset: behaviorPair('displacementMap', 'uvOffset'),
        uvScale: behaviorPair('displacementMap', 'uvScale'),
        uvRotation: behaviorNumber('displacementMap', 'uvRotation'),
      })
      .strict(),
    z
      .object({
        kind: z.literal('interactiveRipple'),
        centerMode: rippleCenterMode,
        center: behaviorPair('interactiveRipple', 'center'),
        radius: behaviorNumber('interactiveRipple', 'radius'),
        amplitude: behaviorNumber('interactiveRipple', 'amplitude'),
        wavelength: behaviorNumber('interactiveRipple', 'wavelength'),
        speed: behaviorNumber('interactiveRipple', 'speed'),
        phase: behaviorNumber('interactiveRipple', 'phase'),
        clock: deformationClock,
        influence: influenceSchemaFor(asset),
      })
      .strict(),
  ]);
export const compositingSchemaFor = <T extends z.ZodType>(asset: T) =>
  z
    .object({
      blendMode: z.enum(stageBlendModes).optional(),
      clip: rect.optional(),
      colorMatrix: z.array(finite).length(20).optional(),
      emission: z
        .object({
          tint: z
            .string()
            .regex(/^#(?:[0-9a-fA-F]{3}|[0-9a-fA-F]{6}(?:[fF]{2})?)$/u)
            .optional(),
          strength: finite.min(0).max(emissionRules.maximumStrength).optional(),
          mask: z
            .object({
              image: asset,
              channel: z.enum(visualMaskRules.channels).optional(),
            })
            .strict()
            .optional(),
        })
        .strict()
        .optional(),
      blurRadius: finite.min(0).max(maximumBlurRadius).optional(),
      mask: z
        .object({
          image: asset.optional(),
          output: stageSurfaceSourceSchema.optional(),
          channel: z.enum(visualMaskRules.channels).optional(),
          coordinates: z.enum(visualMaskRules.coordinates).optional(),
          offset: maskPair('offset'),
          scale: maskPair('scale'),
          rotation: maskNumber('rotation'),
          invert: z.boolean().optional(),
          coverage: z.enum(visualMaskRules.coverage).optional(),
          cutoff: maskNumber('cutoff'),
          feather: maskNumber('feather'),
        })
        .strict()
        .optional(),
    })
    .strict();

export const spatialLightSchema = nativeOperation(
  'spatial.light-bounds',
  z
    .discriminatedUnion('kind', [
      z
        .object({
          kind: z.literal('hemisphere'),
          ...lightCommon,
          skyColor: spatialVisualColorSchema.optional(),
          groundColor: spatialVisualColorSchema.optional(),
        })
        .strict(),
      z
        .object({
          kind: z.literal('directional'),
          ...lightCommon,
          ...lightColor,
          ...lightShadow,
          shadowExtent: positive.optional(),
          shadowFar: positive.optional(),
        })
        .strict(),
      z
        .object({
          kind: z.literal('point'),
          ...lightCommon,
          ...lightColor,
          range: positive.optional(),
        })
        .strict(),
      z
        .object({
          kind: z.literal('spot'),
          ...lightCommon,
          ...lightColor,
          ...lightShadow,
          range: positive.optional(),
          innerConeAngleDeg: nonnegative.lt(90).optional(),
          outerConeAngleDeg: nonnegative.lt(90).optional(),
        })
        .strict(),
    ])
    .superRefine((light, ctx) => {
      const issue = (field: string, message: string) =>
        ctx.addIssue({ code: 'custom', path: [field], message });
      if (light.kind === 'directional' && (light.shadowFar ?? 40) <= (light.shadowNear ?? 0.1))
        issue('shadowFar', 'Shadow far must exceed shadow near.');
      if (light.kind === 'spot') {
        const outer = light.outerConeAngleDeg ?? 45;
        if ((light.innerConeAngleDeg ?? 0) > outer)
          issue('innerConeAngleDeg', 'Inner cone must not exceed outer cone.');
        if (light.castShadows && (outer <= 0 || (light.range ?? 10) <= (light.shadowNear ?? 0.1)))
          issue(
            'castShadows',
            'Shadow-casting spot requires a positive outer cone and range beyond shadow near.',
          );
      }
    }),
);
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
      containment: rect.optional(),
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
    output: stageSurfaceSourceSchema.optional(),
    materialApplication: stageMaterialApplicationSchema.optional(),
    transparent: z.boolean().optional(),
    castShadows: z.boolean().optional(),
    receiveShadows: z.boolean().optional(),
  })
  .strict();
// Binding keys take precedence over direct glTF names; a direct name need not
// have the syntax of a NovelTea record ID.
const modelSelector = z.string().min(1);

// The native compiled decoder enforces the same action-dependent contract.
// Use presence rather than truthiness: zero weight and false visibility are
// meaningful writes.
export function validateModelPlaybackCommand(
  command: {
    action: string;
    clip?: string | number;
    clipAsset?: unknown;
    seconds?: number;
    node?: string | number;
    transform?: unknown;
    layer?: number;
    mode?: string;
    weight?: number;
    mask?: string[];
    fadeMs?: number;
    morphTarget?: string;
    morphWeight?: number;
    visible?: boolean;
    gaze?: unknown;
    ik?: unknown;
    expression?: string;
    expressionWeight?: number;
  },
  context: z.RefinementCtx,
) {
  const { action } = command;
  const issue = (field: string, message: string) =>
    context.addIssue({ code: 'custom', path: [field], message });
  const clipAction = ['play', 'pause', 'resume', 'seek'].includes(action);
  if (clipAction && command.clip === undefined) issue('clip', 'Model action requires a clip.');
  if (
    command.clipAsset !== undefined &&
    (command.clip === undefined || (!clipAction && action !== 'stop'))
  )
    issue('clipAsset', 'clipAsset requires a clip playback action and selector.');
  if (action === 'seek' && command.seconds === undefined)
    issue('seconds', 'Model seek requires seconds.');
  const nodeAction = [
    'override-node',
    'clear-node-override',
    'set-node-visibility',
    'clear-node-visibility',
  ].includes(action);
  if (nodeAction && command.node === undefined) issue('node', 'Model action requires a node.');
  if (action === 'override-node' && command.transform === undefined)
    issue('transform', 'Model node override requires a transform.');
  if (action === 'set-layer' && command.layer === undefined)
    issue('layer', 'Model set-layer requires a layer.');
  if (command.layer !== undefined && !clipAction && action !== 'stop' && action !== 'set-layer')
    issue('layer', 'Unexpected Model layer field.');
  if (action !== 'play' && action !== 'set-layer')
    for (const field of ['mode', 'weight', 'mask'] as const)
      if (command[field] !== undefined) issue(field, 'Layer policy requires play or set-layer.');
  if (command.fadeMs && action !== 'play') issue('fadeMs', 'Model fade requires play.');
  const morphAction = action === 'set-morph-weight' || action === 'clear-morph-weight';
  if (morphAction && command.morphTarget === undefined)
    issue('morphTarget', 'Model morph action requires a morph selector.');
  if (!morphAction && command.morphTarget !== undefined)
    issue('morphTarget', 'Unexpected Model morph selector.');
  if ((command.morphWeight !== undefined) !== (action === 'set-morph-weight'))
    issue('morphWeight', 'Only set-morph-weight requires a morph weight.');
  for (const [field, expected] of [
    ['gaze', action === 'set-gaze'],
    ['ik', action === 'set-ik'],
    ['expression', action === 'set-expression'],
    ['expressionWeight', action === 'set-expression'],
  ] as const)
    if ((command[field] !== undefined) !== expected)
      issue(field, 'Unexpected or missing humanoid command field.');
  if (['set-gaze', 'clear-gaze', 'set-ik', 'clear-ik', 'set-expression'].includes(action))
    for (const field of ['clip', 'node', 'transform', 'seconds'] as const)
      if (command[field] !== undefined) issue(field, 'Unexpected humanoid command field.');
  if ((command.visible !== undefined) !== (action === 'set-node-visibility'))
    issue('visible', 'Only set-node-visibility requires a visibility value.');
}
const modelNodeOverride = z
  .object({
    position: vec3.optional(),
    rotationDeg: vec3.optional(),
    scale: vec3.optional(),
    mode: z.enum(['replace', 'additive']).optional(),
  })
  .strict();
const modelInitialClipSchema = z
  .object({
    clip: modelSelector,
    clipAsset: assetRefSchema.optional(),
    loopMode: z.enum(['once', 'loop', 'ping-pong']).optional(),
    rate: positive.max(64).optional(),
    paused: z.boolean().optional(),
    clock: z.enum(['gameplay', 'ambient']).optional(),
    layer: z.number().int().min(0).max(7).optional(),
    mode: z.enum(['override', 'additive']).optional(),
    weight: z.number().finite().min(0).max(1).optional(),
    mask: z.array(modelSelector).max(512).optional(),
  })
  .strict();
const modelWorldPointTargetSchema = z
  .object({ kind: z.literal('worldPoint'), position: vec3 })
  .strict();
const modelStageNodeTargetSchema = z
  .object({
    kind: z.literal('stageNode'),
    address: z
      .object({
        compositionInstances: z.array(z.array(entityIdSchema).min(1).max(128)).max(16),
        terminal: z.array(entityIdSchema).min(1).max(128),
      })
      .strict(),
    offset: vec3.optional(),
  })
  .strict();
const modelAnchorTargetSchema = z
  .object({ kind: z.literal('anchor'), anchor: entityIdSchema, offset: vec3.optional() })
  .strict();
const modelSmoothMs = z.number().int().min(0).max(4294967295).optional();
const modelGazeWeight = z.number().finite().min(0).max(1).optional();
export const modelGazeEyeOffsetSchema = z
  .object({
    yaw: z.number().finite().min(-60).max(60),
    pitch: z.number().finite().min(-60).max(60),
  })
  .strict();
const modelGazeIntentFields = {
  smoothMs: modelSmoothMs,
  headWeight: modelGazeWeight,
  neckWeight: modelGazeWeight,
  chestWeight: modelGazeWeight,
  eyeOffsetDeg: modelGazeEyeOffsetSchema.optional(),
};
export const modelAuthoritativeGazeSchema = z.discriminatedUnion('kind', [
  z.object({ kind: z.literal('none'), ...modelGazeIntentFields }).strict(),
  z.object({ kind: z.literal('activeCamera'), ...modelGazeIntentFields }).strict(),
  modelWorldPointTargetSchema.extend(modelGazeIntentFields),
  modelStageNodeTargetSchema.extend(modelGazeIntentFields),
  modelAnchorTargetSchema.extend(modelGazeIntentFields),
]);
export const modelIkIntentSchema = z
  .object({
    binding: z.union([
      z.object({ limb: z.enum(['leftArm', 'rightArm', 'leftLeg', 'rightLeg']) }).strict(),
      z.object({ start: modelSelector, mid: modelSelector, end: modelSelector }).strict(),
    ]),
    target: z.discriminatedUnion('kind', [
      modelWorldPointTargetSchema,
      modelStageNodeTargetSchema,
      modelAnchorTargetSchema,
    ]),
    // The native occurrence compiler validates the unit pole and resolves
    // named bindings against the selected Model's writable ancestry.
    poleVector: vec3.optional(),
    weight: finite.min(0).max(1).optional(),
    twistAngleDeg: finite.optional(),
    soften: finite.min(0).max(1).optional(),
    smoothMs: modelSmoothMs,
  })
  .strict();
// Command bindings are resolved indices or canonical limbs; authored Model
// attachment bindings may additionally use source names and Model Binding keys.
export const modelIkCommandIntentSchema = modelIkIntentSchema.extend({
  binding: z.union([
    z.object({ limb: z.enum(['leftArm', 'rightArm', 'leftLeg', 'rightLeg']) }).strict(),
    z
      .object({
        start: z.number().int().min(0).max(1023),
        mid: z.number().int().min(0).max(1023),
        end: z.number().int().min(0).max(1023),
      })
      .strict(),
  ]),
});
export const modelAttachmentSchema = z
  .object({
    asset: assetRefSchema,
    castShadows: z.boolean().optional(),
    receiveShadows: z.boolean().optional(),
    scene: modelSelector.optional(),
    sceneOrdinal: z
      .object({
        index: z.number().int().nonnegative().max(4294967295),
        sourceRevision: z.string().regex(/^sha256:[0-9a-f]{64}$/u),
      })
      .strict()
      .optional(),
    roots: z.array(modelSelector).min(1).max(512).optional(),
    rootTransformMode: z.enum(['model-owned', 'stage-owned']).optional(),
    excludedClips: z.array(modelSelector).max(128).optional(),
    textureOverrides: z.record(modelSelector, modelTextureChannelsSchema).optional(),
    materialOverrides: z
      .record(
        modelSelector,
        z
          .object({
            material: materialRefSchema.optional(),
            parameters: materialApplicationSchema.shape.parameters.removeDefault().optional(),
            textures: stageMaterialApplicationSchema.shape.textures.removeDefault().optional(),
            textureOverrides: modelTextureChannelsSchema.optional(),
            alphaMode: z.enum(['opaque', 'mask', 'blend']).optional(),
            alphaCutoff: z.number().finite().min(0).max(1).optional(),
            doubleSided: z.boolean().optional(),
          })
          .strict(),
      )
      .optional(),
    nodeOverrides: z.record(modelSelector, modelNodeOverride).optional(),
    morphWeights: z.record(modelSelector, z.number().finite().min(-4).max(4)).optional(),
    expressionWeights: z.record(modelSelector, finite.min(0).max(1)).optional(),
    gaze: modelAuthoritativeGazeSchema.optional(),
    gazeBinding: z
      .object({
        head: modelSelector,
        neck: modelSelector.optional(),
        chest: modelSelector.optional(),
      })
      .strict()
      .optional(),
    ik: z.array(modelIkIntentSchema).max(4).optional(),
    nodeVisibility: nativeOperation(
      'spatial.model-node-visibility-count',
      z.record(modelSelector, z.boolean()).refine((value) => Object.keys(value).length <= 512, {
        message: 'Model node visibility supports at most 512 nodes.',
      }),
    ).optional(),
    clips: z.array(modelInitialClipSchema).max(128).optional(),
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
    modelNode: modelSelector.optional(),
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
    cursor: cursorTargetSchema.optional(),
    sampleVisualAlpha: z.boolean().optional(),
    target: inputTarget.optional(),
    signal: compositionSchemas.emission.optional(),
  })
  .strict();
export const stageNamedInputRegionSchema = inputRegion.extend({ id: entityIdSchema });
export const MAX_STAGE_SURFACE_AXIS = 8192;
export const MAX_STAGE_SURFACE_PIXELS = 16_777_216;
export const MAX_STAGE_SURFACE_SCALE = 2;
const surfaceAxis = z.number().int().min(1).max(MAX_STAGE_SURFACE_AXIS);

export function layoutSurfaceSizeError(size: { width: number; height: number }): string | null {
  return size.width * size.height > MAX_STAGE_SURFACE_PIXELS
    ? 'A surface can have at most 16777216 pixels.'
    : null;
}

const layoutSurface = nativeOperation(
  'spatial.layout-surface-size',
  z
    .object({
      layout: layoutRefSchema,
      surface: entityIdSchema,
      width: surfaceAxis,
      height: surfaceAxis,
      materialApplication: stageMaterialApplicationSchema.optional(),
    })
    .strict()
    .superRefine((value, ctx) => {
      const error = layoutSurfaceSizeError(value);
      if (error) ctx.addIssue({ code: 'custom', path: [], message: error });
    }),
);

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

export const stageTextContentSchema = withSchemaDocumentation(
  z
    .object({
      markup: z.enum(['plain', 'active-text']),
      source: z.discriminatedUnion('kind', [
        z.object({ kind: z.literal('inline'), text: z.string() }).strict(),
        z.object({ kind: z.literal('localized'), key: namedMessageKeySchema }).strict(),
      ]),
    })
    .strict(),
  { name: 'StageTextContent' },
);

export const stageTextSchema = withSchemaDocumentation(
  z
    .object({
      content: stageTextContentSchema,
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

const gridMeshAxis = z.number().int().min(1).max(stageNodeGridMeshRules.maxCellsPerAxis);
export const spatialGridMeshSchema = z
  .object({ columns: gridMeshAxis, rows: gridMeshAxis })
  .strict();

const activityName = z
  .string()
  .min(1)
  .regex(/^[^./~]+$/u);
const activityPayloadSchema = z
  .object({
    type: z.enum(['boolean', 'integer', 'number', 'string', 'enum']),
    values: z.array(z.string().min(1)).min(1).optional(),
  })
  .strict();
export const stageActivityContractSchema = z
  .object({
    inputs: z.record(activityName, compositionInputTypeSchema).optional(),
    outcomes: z.record(
      activityName,
      z.object({ payload: activityPayloadSchema.optional() }).strict(),
    ),
    allowCancel: z.boolean().optional(),
  })
  .strict();

// Source and wire share every non-reference field. References retain their
// respective authored and compiled discriminators.
export const stageControllerSchemaFor = <
  S extends z.ZodType,
  A extends z.ZodType,
  M extends z.ZodType,
  N extends z.ZodType,
  C extends z.ZodType,
  G extends z.ZodType,
  L extends z.ZodType,
>(
  script: S,
  asset: A,
  material: M,
  animation: N,
  composition: C,
  stage: G,
  layout: L,
) =>
  z
    .object({
      script,
      clock: z.enum(['gameplay', 'unscaled']).optional(),
      fixedStepMs: z.number().int().min(8).max(250).optional(),
      escapeBehavior: z.enum(['shell-pause', 'cancel-activity', 'controller-input']).optional(),
      maxTransientNodes: z.number().int().min(1).max(2048).optional(),
      hudLayout: layout
        .optional()
        .describe('Layout whose contract.hud this Controller supplies. Never mounts UI by itself.'),
      activityContract: stageActivityContractSchema.optional(),
      dependencies: z
        .object({
          assets: z.array(asset).optional(),
          models: z.array(asset).optional(),
          materials: z.array(material).optional(),
          animations: z.array(animation).optional(),
          textStyles: z.array(entityIdSchema).optional(),
          compositions: z.array(composition).optional(),
          audio: z.array(asset).optional(),
          stages: z.array(stage).optional(),
        })
        .strict()
        .optional(),
    })
    .strict();

type ControllerContract = {
  escapeBehavior?: string;
  activityContract?: z.infer<typeof stageActivityContractSchema>;
  dependencies?: Record<string, unknown[] | undefined>;
  inferredDependencies?: Record<string, unknown[] | undefined>;
};
export function validateControllerSchema<T extends z.ZodType>(schema: T) {
  return nativeOperation(
    'spatial.controller',
    schema.superRefine((raw, ctx) => {
      const value = raw as ControllerContract;
      const activity = value.activityContract;
      const issue = (path: (string | number)[], message: string) =>
        ctx.addIssue({ code: 'custom', path, message });
      if (value.escapeBehavior === 'cancel-activity' && !activity?.allowCancel)
        issue(['escapeBehavior'], 'Cancel-activity requires a cancellable Activity Contract.');
      const checkType = (type: z.infer<typeof compositionInputTypeSchema>, path: string[]) => {
        for (const [kind, field] of [
          ['enum', 'values'],
          ['asset', 'allowedKinds'],
          ['text-style', 'allowedStyles'],
        ] as const) {
          const values = type[field];
          if (
            type.type === kind
              ? !values?.length || new Set(values).size !== values.length
              : values !== undefined
          )
            issue([...path, field], 'Type domain must be nonempty, unique and applicable.');
        }
      };
      if (activity) {
        if (!Object.keys(activity.outcomes).length)
          issue(['activityContract', 'outcomes'], 'Activity requires at least one named outcome.');
        for (const [name, type] of Object.entries(activity.inputs ?? {}))
          checkType(type, ['activityContract', 'inputs', name]);
        for (const [name, outcome] of Object.entries(activity.outcomes))
          if (outcome.payload)
            checkType(outcome.payload, ['activityContract', 'outcomes', name, 'payload']);
      }
      for (const key of ['dependencies', 'inferredDependencies'] as const)
        for (const [family, entries] of Object.entries(value[key] ?? {}))
          if (
            entries &&
            new Set(entries.map((entry) => JSON.stringify(entry))).size !== entries.length
          )
            issue([key, family], 'Duplicate Controller dependency.');
    }),
  );
}

export const stageControllerSchema = validateControllerSchema(
  stageControllerSchemaFor(
    scriptRefSchema,
    assetRefSchema,
    materialRefSchema,
    animationRefSchema,
    compositionRefSchema,
    stageRefSchema,
    layoutRefSchema,
  ),
);

export const MAX_AMBIENT_MOTION_ENTRIES = 8;
export const ambientMotionEntrySchema = z
  .object({
    id: entityIdSchema,
    track: stageMotionTrackRefSchema
      .optional()
      .describe('May be omitted only when a Composition binding supplies the track.'),
    playbackRate: positive.max(64).optional(),
    enabled: z.boolean().optional(),
  })
  .strict();
export type AmbientMotionEntryData = z.infer<typeof ambientMotionEntrySchema>;

export const ambientMotionBindingFields = ['track', 'enabled', 'playbackRate'] as const;
export type AmbientMotionBindingField = (typeof ambientMotionBindingFields)[number];
export function ambientMotionBindingTarget(entryId: string, field: AmbientMotionBindingField) {
  return `motion.${entryId}.${field}` as const;
}

export const MAX_MODEL_SOCKET_LINKS = 8;
export const modelSocketSchema = z
  .union([
    z
      .object({
        binding: modelSelector.describe('Key of a Node binding on the Model Asset.'),
        cast: entityIdSchema
          .optional()
          .describe('Stage Cast entry ID on the immediate parent anchor.'),
      })
      .strict(),
    z
      .object({
        bone: z.enum(humanoidBoneNames).describe('Canonical bone of the Humanoid Rig.'),
        cast: entityIdSchema
          .optional()
          .describe('Stage Cast entry ID on the immediate parent anchor.'),
      })
      .strict(),
  ])
  .describe(
    "Places this World Node in the frame of one Node of its immediate parent's Model, or of an exact Stage Cast entry anchored on that parent. The transform then applies inside that frame.",
  );
export type ModelSocketData = z.infer<typeof modelSocketSchema>;

const nodeFields = z
  .object({
    id: entityIdSchema,
    transform: spatialTransformSchema.optional(),
    modelSocket: modelSocketSchema.optional(),
    visible: z.boolean().optional(),
    bounds: rect.optional(),
    zpos: finite.optional(),
    zzoom: z.boolean().optional(),
    painterOrder: z.number().int().min(-2147483648).max(2147483647).optional(),
    plane: z.enum(['world-background', 'world-content', 'world-overlay']).optional(),
    anchor: z.boolean().optional(),
    flatten: z.boolean().optional(),
    flattenBounds: rect.optional(),
    gridMesh: spatialGridMeshSchema.optional(),
    flattenMaterialApplication: stageMaterialApplicationSchema.optional(),
    visual: visualSchema.optional(),
    visualOutput: stageSurfaceSourceSchema.optional(),
    visualColor: spatialVisualColorSchema.optional(),
    sourceUv: imageNormalizedRectSchema.optional(),
    visualClock: z.enum(['gameplay', 'unscaled-presentation']).optional(),
    visualOpacity: finite.min(0).max(1).optional(),
    scrollPerSecond: z.tuple([finite, finite]).optional(),
    canvasLayout: z
      .object({
        layout: layoutRefSchema,
        mode: z.enum(['bounds', 'screen']),
        condition: conditionSchema.optional(),
        order: z.number().int().min(-2147483648).max(2147483647).optional(),
        duringModalActivity: z.enum(['hide', 'visible']).optional(),
      })
      .strict()
      .optional(),
    materialApplication: stageMaterialApplicationSchema.optional(),
    mesh: mesh.optional(),
    model: modelAttachmentSchema.optional(),
    light: spatialLightSchema.optional(),
    compositing: compositingSchemaFor(assetRefSchema).optional(),
    deformation: deformationSchemaFor(assetRefSchema).optional(),
    audioSource: stageAudioSourceSchemaFor(assetRefSchema).optional(),
    simulationSurface: simulationSurfaceSchemaFor(stageMaterialApplicationSchema).optional(),
    particleEmitter: particleEmitterSchemaFor(stageMaterialApplicationSchema).optional(),
    camera: spatialCameraSchema.optional(),
    inputRegion: inputRegion.optional(),
    inputRegions: z.array(stageNamedInputRegionSchema).max(128).optional(),
    colliders: collidersSchema.optional(),
    layoutSurface: layoutSurface.optional(),
    dropSurface: dropSurfaceSchemaFor(assetRefSchema).optional(),
    text: stageTextSchema.optional(),
    composition: compositionRefSchema.optional(),
    inputs: compositionSchemas.mountValues.optional(),
    bindings: compositionBindingsSchema.optional(),
    motion: z.array(ambientMotionEntrySchema).min(1).max(MAX_AMBIENT_MOTION_ENTRIES).optional(),
    reactiveDrivers: z.array(reactiveDriverSchema).max(64).optional(),
    controller: stageControllerSchema.optional(),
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

export function stageSurfaceSizeError(size: {
  scale?: number;
  width?: number;
  height?: number;
}): string | null {
  if ((size.width === undefined) !== (size.height === undefined))
    return 'A fixed surface size needs both width and height.';
  if (size.width === undefined || size.height === undefined) return null;
  if (size.scale !== undefined) return 'Use either a scale or a fixed surface size.';
  return layoutSurfaceSizeError({ width: size.width, height: size.height });
}

const nodeAddress = z
  .object({
    compositionInstances: z.array(z.array(entityIdSchema).min(1)),
    terminal: z.array(entityIdSchema).min(1),
  })
  .strict();
export const MAX_STAGE_OUTPUT_POSTPROCESS_PASSES = 4;

export const stageOutputPassClockValues = ['gameplay', 'unscaled'] as const;

export const stageOutputPassSchema = materialApplicationSchema.extend({
  clock: z
    .enum(stageOutputPassClockValues)
    .optional()
    .describe('Clock of the occurrence-time facet. Defaults to gameplay.'),
});
export type StageOutputPass = z.infer<typeof stageOutputPassSchema>;

export const MAX_STAGE_BLOOM_THRESHOLD = 64;
export const MAX_STAGE_BLOOM_INTENSITY = 16;
export const DEFAULT_STAGE_BLOOM = {
  threshold: 1,
  softKnee: 0.5,
  intensity: 0.8,
  scatter: 0.7,
} as const;

export const spatialBloomSchema = z
  .object({
    threshold: z
      .number()
      .min(0)
      .max(MAX_STAGE_BLOOM_THRESHOLD)
      .optional()
      .describe('Linear brightness where glow starts. Defaults to 1.'),
    softKnee: z
      .number()
      .min(0)
      .max(1)
      .optional()
      .describe('Softness of the threshold as a fraction of it. Defaults to 0.5.'),
    intensity: z
      .number()
      .min(0)
      .max(MAX_STAGE_BLOOM_INTENSITY)
      .optional()
      .describe('Brightness of the glow. Defaults to 0.8.'),
    scatter: z
      .number()
      .min(0)
      .max(1)
      .optional()
      .describe('Weight of the wider glow levels. Defaults to 0.7.'),
  })
  .strict();

/** Viewport IDs and surface names share one namespace per Stage. Undefined when unnamed. */
export function stageOutputName(output: {
  id?: string;
  target: { kind: string; surface?: string };
}): string | undefined {
  return output.target.kind === 'surface' ? output.target.surface : output.id;
}

export const spatialOutputSchema = z
  .object({
    id: entityIdSchema
      .optional()
      .describe(
        'Name of a viewport output, unique among the viewport IDs and surface names of this Stage. A surface output is named by its surface.',
      ),
    camera: nodeAddress,
    colorPipeline: spatialColorPipelineSchema
      .optional()
      .describe('Defaults to sdr. hdr renders the output in linear RGBA16F and resolves to SDR.'),
    bloom: spatialBloomSchema
      .optional()
      .describe('Glow from bright visible pixels. Requires hdr. An empty block uses the defaults.'),
    postprocess: z.array(stageOutputPassSchema).max(MAX_STAGE_OUTPUT_POSTPROCESS_PASSES).optional(),
    target: z.discriminatedUnion('kind', [
      z
        .object({
          kind: z.literal('viewport'),
          bounds: rect.optional(),
          admitsInput: z.boolean().optional(),
          visible: z.boolean().optional(),
        })
        .strict(),
      nativeOperation(
        'spatial.surface-output',
        z
          .object({
            kind: z.literal('surface'),
            surface: entityIdSchema,
            scale: positive.max(MAX_STAGE_SURFACE_SCALE).optional(),
            width: surfaceAxis.optional(),
            height: surfaceAxis.optional(),
            exclude: z.array(nodeAddress).optional(),
            forwardInput: z.boolean().optional(),
          })
          .strict()
          .superRefine((target, ctx) => {
            const message = stageSurfaceSizeError(target);
            if (message) ctx.addIssue({ code: 'custom', message });
          }),
      ),
    ]),
  })
  .strict();

// Use the same scoped activity rule for source Stages, inline Stages,
// Compositions and compiled records.
export function validateActivityScope<T extends z.ZodType>(schema: T) {
  return nativeOperation(
    'spatial.activity-scope',
    schema.superRefine((raw, ctx) => {
      type Node = {
        id?: string;
        modelSocket?: { binding?: string; bone?: string; cast?: string };
        controller?: { activityContract?: unknown };
        compositing?: { emission?: unknown; colorMatrix?: unknown };
        light?: unknown;
        visual?: unknown;
        visualOutput?: unknown;
        layoutSurface?: unknown;
        flatten?: boolean;
        flattenBounds?: unknown;
        materialApplication?: unknown;
        visualColor?: unknown;
        sourceUv?: unknown;
        bindings?: Record<string, unknown>;
        simulationSurface?: { pointerBrush?: z.infer<typeof pointerBrushSchema> };
        particleEmitter?: {
          maxParticles?: number;
          burstCount?: number;
          pointerBrush?: z.infer<typeof pointerBrushSchema>;
        };
        reactiveDrivers?: { pointerBrush?: z.infer<typeof pointerBrushSchema> }[];
        motion?: AmbientMotionEntryData[];
        transform?: { rotationDeg?: number[] };
        colliders?: ColliderData[];
        mesh?: {
          primitive?: string;
          transparent?: boolean;
          castShadows?: boolean;
          materialApplication?: unknown;
          texture?: unknown;
          output?: unknown;
        };
        children?: Node[];
      };
      const value = raw as {
        space?: string;
        cast?: readonly { id?: string; node?: readonly string[] }[];
        toneMapping?: unknown;
        springWind?: unknown;
        audioListener?: { compositionInstances: string[][]; terminal: string[] };
        outputs?: readonly {
          id?: string;
          target?: { kind: string; surface?: string };
          colorPipeline?: unknown;
          bloom?: unknown;
        }[];
        nodes: Node[];
      };
      const hasHdrOutput =
        Array.isArray(value.outputs) &&
        value.outputs.some((output) => output?.colorPipeline === 'hdr');
      const outputNames = new Set<string>();
      if (Array.isArray(value.outputs))
        value.outputs.forEach((output, index) => {
          if (output?.target) {
            const surface = output.target.kind === 'surface';
            if (surface && output.id !== undefined)
              ctx.addIssue({
                code: 'custom',
                path: ['outputs', index, 'id'],
                message: 'A surface output is named by its surface.',
              });
            const name = stageOutputName({ id: output.id, target: output.target });
            if (name !== undefined && outputNames.has(name))
              ctx.addIssue({
                code: 'custom',
                path: ['outputs', index, ...(surface ? ['target', 'surface'] : ['id'])],
                message: 'Viewport IDs and surface names must be unique within a Stage.',
              });
            if (name !== undefined) outputNames.add(name);
          }
          if (output?.bloom !== undefined && output.colorPipeline !== 'hdr')
            ctx.addIssue({
              code: 'custom',
              path: ['outputs', index, 'bloom'],
              message: 'Bloom requires an HDR output.',
            });
        });
      if (
        value.space === 'canvas-2d' &&
        value.toneMapping !== undefined &&
        value.toneMapping !== 'none' &&
        !hasHdrOutput
      )
        ctx.addIssue({
          code: 'custom',
          path: ['toneMapping'],
          message: 'Canvas2D requires tone mapping to be none unless an output uses HDR.',
        });
      if (value.space === 'canvas-2d' && value.springWind !== undefined)
        ctx.addIssue({
          code: 'custom',
          path: ['springWind'],
          message: 'Spring wind requires World3D.',
        });
      if (value.audioListener) {
        const { compositionInstances, terminal } = value.audioListener;
        let siblings: Node[] | undefined = value.nodes;
        const owned =
          compositionInstances.length === 0 &&
          terminal.every((segment) => {
            const next: Node | undefined = siblings?.find((node) => node.id === segment);
            siblings = next?.children;
            return next !== undefined;
          });
        if (!owned)
          ctx.addIssue({
            code: 'custom',
            path: ['audioListener'],
            message: 'The Audio Listener must be a Node owned by this Stage.',
          });
      }
      let seen = false;
      const visit = (
        nodes: Node[],
        path: (string | number)[],
        parentTilted = false,
        parentPath: string[] = [],
      ) => {
        nodes.forEach((node, index) => {
          const nodePath = [...path, index];
          if (node.modelSocket?.cast !== undefined) {
            const entry = value.cast?.find((item) => item?.id === node.modelSocket?.cast);
            if (value.space !== 'world-3d') {
              ctx.addIssue({
                code: 'custom',
                path: [...nodePath, 'modelSocket', 'cast'],
                message: 'A cast Model Socket requires a World3D Stage.',
              });
            } else if (
              parentPath.length === 0 ||
              !entry ||
              !Array.isArray(entry.node) ||
              entry.node.length !== parentPath.length ||
              entry.node.some((segment, i) => segment !== parentPath[i])
            ) {
              ctx.addIssue({
                code: 'custom',
                path: [...nodePath, 'modelSocket', 'cast'],
                message:
                  'A cast Model Socket requires its Stage Cast entry on the immediate parent anchor.',
              });
            }
          }
          const tilted = parentTilted || hasPitchOrRoll(node.transform?.rotationDeg);
          for (const problem of colliderViolations(node.colliders ?? [], value.space, tilted))
            ctx.addIssue({
              code: 'custom',
              path: [...nodePath, 'colliders', ...problem.path],
              message: problem.message,
            });
          if (!stageNodeHasPointerBounds(value.space, node)) {
            const requireBounds = (
              brush: z.infer<typeof pointerBrushSchema> | undefined,
              path: (string | number)[],
            ) => {
              if (brush && !brush.interactionBounds)
                ctx.addIssue({
                  code: 'custom',
                  path: [...nodePath, ...path, 'pointerBrush', 'interactionBounds'],
                  message:
                    'Pointer brush requires interactionBounds on a Node without bounded geometry.',
                });
            };
            requireBounds(node.simulationSurface?.pointerBrush, ['simulationSurface']);
            requireBounds(node.particleEmitter?.pointerBrush, ['particleEmitter']);
            node.reactiveDrivers?.forEach((driver, i) =>
              requireBounds(driver.pointerBrush, ['reactiveDrivers', i]),
            );
          }
          if (billboardViolation(value.space, node))
            ctx.addIssue({
              code: 'custom',
              path: [...nodePath, 'transform', 'billboard'],
              message: 'Billboard requires World3D.',
            });
          for (const attachment of attachmentViolations(value.space, node))
            ctx.addIssue({
              code: 'custom',
              path: [...nodePath, attachment],
              message: 'Invalid Stage Node attachment: ' + attachment,
            });
          if (blendModeViolation(node))
            ctx.addIssue({
              code: 'custom',
              path: [...nodePath, 'compositing', 'blendMode'],
              message: 'Blend Mode on a Mesh requires a transparent Mesh.',
            });
          if (
            (node.particleEmitter?.burstCount ?? 1) > (node.particleEmitter?.maxParticles ?? 1024)
          )
            ctx.addIssue({
              code: 'custom',
              path: [...nodePath, 'particleEmitter', 'burstCount'],
              message: 'burstCount must not exceed maxParticles.',
            });
          if (node.particleEmitter && !node.flatten)
            for (const field of ['emission', 'colorMatrix'] as const)
              if (node.compositing?.[field] !== undefined)
                ctx.addIssue({
                  code: 'custom',
                  path: [...nodePath, 'compositing', field],
                  message: 'A Particle Emitter supports only Blend Mode and Visual Mask.',
                });
          if (node.compositing?.emission && !emissionAllowed(node))
            ctx.addIssue({
              code: 'custom',
              path: [...nodePath, 'compositing', 'emission'],
              message: 'Emission requires a Mesh without a Material.',
            });
          const maskViolation = visualMaskViolation(node);
          if (maskViolation)
            ctx.addIssue({
              code: 'custom',
              path: [...nodePath, ...maskViolation.path],
              message: maskViolation.message,
            });
          if (blurViolation(node))
            ctx.addIssue({
              code: 'custom',
              path: [...nodePath, 'compositing', 'blurRadius'],
              message: 'Blur requires a flattened group.',
            });
          for (const violation of canvasBoundsViolations(value.space, node))
            ctx.addIssue({
              code: 'custom',
              path: [...nodePath, ...violation.path],
              message: violation.message,
            });
          const deformation = deformationViolation(node);
          if (deformation)
            ctx.addIssue({
              code: 'custom',
              path: [...nodePath, 'deformation'],
              message: deformation,
            });
          const shape =
            (node as { deformation?: { kind?: string } & Record<string, unknown> }).deformation ??
            {};
          for (const item of stageParameters('deformation', shape.kind, 'authored')) {
            const direction = shape[item.parameter] as [number, number] | undefined;
            if (item.domain.nonzero && direction && !stageParameterAccepts(item, direction))
              ctx.addIssue({
                code: 'custom',
                path: [...nodePath, 'deformation', item.parameter],
                message: 'A deformation direction must not be zero.',
              });
          }
          const gridMesh = gridMeshViolation(value.space, node);
          if (gridMesh)
            ctx.addIssue({ code: 'custom', path: [...nodePath, 'gridMesh'], message: gridMesh });
          if (node.visualOutput !== undefined && node.visual !== undefined)
            ctx.addIssue({
              code: 'custom',
              path: [...nodePath, 'visualOutput'],
              message: 'A Visual shows either a source or a Stage Output.',
            });
          if (
            node.mesh?.output !== undefined &&
            (node.mesh.texture !== undefined ||
              node.mesh.materialApplication !== undefined ||
              node.layoutSurface !== undefined)
          )
            ctx.addIssue({
              code: 'custom',
              path: [...nodePath, 'mesh', 'output'],
              message:
                'A Mesh that shows a Stage Output cannot have a texture, a Material or a Layout Surface.',
            });
          if (node.mesh?.transparent && node.mesh.castShadows)
            ctx.addIssue({
              code: 'custom',
              path: [...nodePath, 'mesh', 'castShadows'],
              message: 'Blend-only Mesh cannot cast shadows.',
            });
          if (node.mesh?.materialApplication !== undefined && node.mesh.transparent !== undefined)
            ctx.addIssue({
              code: 'custom',
              path: [...nodePath, 'mesh', 'transparent'],
              message: 'Mesh transparency is controlled by its Material alpha mode.',
            });
          if (node.controller?.activityContract !== undefined) {
            if (!value.space || seen)
              ctx.addIssue({
                code: 'custom',
                path: [...nodePath, 'controller', 'activityContract'],
                message: 'Only one Stage-owned node may declare an activity contract.',
              });
            seen = true;
          }
          const entries = node.motion ?? [];
          entries.forEach((entry, entryIndex) => {
            if (entries.findIndex((other) => other.id === entry.id) !== entryIndex)
              ctx.addIssue({
                code: 'custom',
                path: [...nodePath, 'motion', entryIndex, 'id'],
                message: `Duplicate Ambient Motion Entry ID '${entry.id}'.`,
              });
            if (!entry.track && !node.bindings?.[ambientMotionBindingTarget(entry.id, 'track')])
              ctx.addIssue({
                code: 'custom',
                path: [...nodePath, 'motion', entryIndex, 'track'],
                message: 'An Ambient Motion Entry needs a track or a binding that supplies one.',
              });
          });
          for (const [target, binding] of Object.entries(node.bindings ?? {})) {
            if (
              target.startsWith('motion.') &&
              !entries.some((entry) =>
                ambientMotionBindingFields.some(
                  (field) => ambientMotionBindingTarget(entry.id, field) === target,
                ),
              )
            )
              ctx.addIssue({
                code: 'custom',
                path: [...nodePath, 'bindings', target],
                message:
                  'A motion binding must be motion.<entry>.track, .enabled or .playbackRate for an entry of this Node.',
              });
            if (binding && typeof binding === 'object' && 'from' in binding) {
              const from = (binding as { from: [number, number] }).from;
              if (!(from[0] < from[1]))
                ctx.addIssue({
                  code: 'custom',
                  path: [...nodePath, 'bindings', target, 'from'],
                  message: 'Response Mapping requires from[0] < from[1].',
                });
            }
          }
          if (node.children)
            visit(
              node.children,
              [...nodePath, 'children'],
              tilted,
              node.id !== undefined ? [...parentPath, node.id] : parentPath,
            );
        });
      };
      visit(value.nodes, ['nodes']);
    }),
  );
}

const stageDataFields = z
  .object({
    kind: z.literal('stage'),
    space: z.enum(['canvas-2d', 'world-3d']),
    toneMapping: spatialToneMappingSchema
      .optional()
      .describe(
        'Defaults to none on Canvas2D and ACES on World3D. SDR-only Canvas2D accepts only none; Canvas2D with an HDR output accepts none, aces, or reinhard.',
      ),
    springWind: vec3.optional(),
    audioListener: nodeAddress
      .optional()
      .describe(
        'Node of this Stage that hears it. Omit to listen from the first visible viewport Camera. Without either, the Stage is silent.',
      ),
    continuity: z.enum(['room-local', 'continuous']).optional(),
    cast: z
      .array(
        z
          .object({
            id: entityIdSchema,
            node: z.array(entityIdSchema).min(1).max(128),
            character: characterRefSchema,
            condition: conditionSchema,
            profileId: entityIdSchema.optional(),
            poseId: entityIdSchema.optional(),
            expressionId: entityIdSchema.optional(),
            appearanceId: entityIdSchema.optional(),
            idleId: entityIdSchema.optional(),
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

export const stageDataSchema = withSchemaDocumentation(validateActivityScope(stageDataFields), {
  notes: [
    'A standalone Stage owns spatial geometry, not Room identity. Mount it from a Room to select its camera and semantic bindings.',
  ],
  examples: [
    {
      title: 'Shared 3D Stage with two camera poses',
      value: {
        kind: 'stage',
        space: 'world-3d',
        continuity: 'continuous',
        nodes: [
          {
            id: 'cam-kitchen',
            transform: { position: [-1, 0, 6] },
            camera: { projection: 'perspective-3d', fovDeg: 50 },
          },
          {
            id: 'cam-dining',
            transform: { position: [1, 0, 6] },
            camera: { projection: 'perspective-3d', fovDeg: 50 },
          },
        ],
        outputs: [
          {
            camera: { compositionInstances: [], terminal: ['cam-kitchen'] },
            target: { kind: 'viewport' },
          },
        ],
      },
    },
  ],
});

export const compositionDataSchema = validateActivityScope(
  z
    .object({
      kind: z.literal('composition'),
      nodes: z.array(stageNodeSchema),
      motionTracks: z.array(motionTrackSchema).optional(),
      inputs: compositionSchemas.inputs.optional(),
      signals: compositionSignalsSchema.optional(),
      surfaces: compositionSurfacesSchema.optional(),
    })
    .strict(),
);

export const stageMountOptionsShape = {
  order: z.number().int().min(-2147483648).max(2147483647).optional(),
  bounds: imageNormalizedRectSchema.optional(),
  visible: z.boolean().optional(),
  admitsInput: z.boolean().optional(),
  duringModalActivity: z.enum(['hide', 'visible']).optional(),
};

export const sessionStageMountSchema = z
  .object({ slotId: entityIdSchema, stage: stageRefSchema, ...stageMountOptionsShape })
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
            label: textContentSchema.optional(),
            occupants: z
              .array(
                z
                  .object({
                    id: entityIdSchema,
                    interactable: interactableInstanceRefSchema,
                    condition: conditionSchema,
                    visible: z.boolean().optional(),
                  })
                  .strict(),
              )
              .optional(),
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

// Inline Stages use the same node vocabulary as standalone Stages but cannot
// declare continuity or a standalone record identity. This is the source
// shape for the Room cutover.
export const inlineStageDataSchema = validateActivityScope(
  stageDataFields.omit({ kind: true, continuity: true, space: true, nodes: true }).extend({
    id: entityIdSchema.default('default'),
    space: z.enum(['canvas-2d', 'world-3d']).default('canvas-2d'),
    nodes: z.array(stageNodeSchema).default([]),
    background: nodeFields
      .pick({
        visual: true,
        visualColor: true,
        sourceUv: true,
        plane: true,
        materialApplication: true,
        bounds: true,
        inputRegion: true,
        inputRegions: true,
      })
      .optional(),
  }),
);

export const roomInlineStageMountSchema = roomStageMountSchema
  .omit({ slotId: true, stage: true })
  .extend({ inline: inlineStageDataSchema });

export type InlineStageData = z.infer<typeof inlineStageDataSchema>;
export type RoomInlineStageMount = z.infer<typeof roomInlineStageMountSchema>;
export const roomStageEntrySchema = withSchemaDocumentation(
  z.union([roomStageMountSchema, roomInlineStageMountSchema]),
  {
    notes: [
      'Inline Stage identity is its inline.id (default: default); standalone mounts use slotId. Slot claims attach exact Instance occupants to Stage Node geometry without changing Location.',
    ],
    examples: [
      {
        title: 'Inline Canvas with background, camera and Interactable slot',
        value: {
          inline: {
            nodes: [
              { id: 'camera', camera: { projection: 'canvas-2d', referenceSize: [1920, 1080] } },
              {
                id: 'backdrop',
                plane: 'world-background',
                visualColor: '#263548',
                bounds: { x: 0, y: 0, width: 1920, height: 1080 },
              },
              {
                id: 'table',
                transform: { position: [960, 540, 0] },
                bounds: { x: 0, y: 0, width: 200, height: 120 },
              },
              {
                id: 'door',
                bounds: { x: 1400, y: 300, width: 220, height: 360 },
                visualColor: '#58a85a',
                inputRegions: [{ id: 'enter', shape: 'bounds' }],
              },
            ],
          },
          slotClaims: [
            {
              node: ['table'],
              placementId: 'table',
              occupants: [
                {
                  id: 'key',
                  interactable: { $ref: { registry: 'interactableInstances', id: 'key' } },
                  condition: { kind: 'always' },
                },
              ],
            },
          ],
        },
      },
      {
        title: 'Mount a continuous Stage and select its camera',
        value: {
          slotId: 'world',
          stage: { $ref: { collection: 'stages', id: 'mansion-floor' } },
          camera: 'cam-kitchen',
        },
      },
    ],
  },
);
export type RoomStageEntry = z.infer<typeof roomStageEntrySchema>;

export function roomStageSlotId(mount: RoomStageEntry): string {
  return 'inline' in mount ? mount.inline.id : mount.slotId;
}

export function roomStageIdentity(roomId: string, mount: RoomStageEntry): string {
  return 'inline' in mount ? `room:${roomId}:${mount.inline.id}` : mount.stage.$ref.id;
}

/** Project a Room-owned Stage onto the same authoring data used by StageEditor. */
export function normalizeInlineStage(inline: InlineStageData): StageData {
  const { id: _id, background, nodes, ...fields } = inline;
  const result: StageData = {
    ...fields,
    kind: 'stage',
    continuity: 'room-local',
    nodes: [...nodes],
  };
  const hasCamera = (items: readonly StageNodeData[]): boolean =>
    items.some((node) => node.camera || hasCamera(node.children ?? []));
  if (!hasCamera(nodes) && fields.outputs === undefined) {
    if (nodes.some((node) => node.id === 'camera'))
      throw new Error('Inline Stage shorthand reserves the root Camera ID camera.');
    result.nodes.unshift(defaultStageData(fields.space).nodes[0]!);
  }
  if (background) {
    if (fields.space !== 'canvas-2d')
      throw new Error('Inline Stage background shorthand requires Canvas2D.');
    if (nodes.some((node) => node.id === 'background'))
      throw new Error('Inline Stage background shorthand reserves the root node ID background.');
    const camera = result.nodes.find((node) => node.camera?.projection === 'canvas-2d')?.camera;
    const [width, height] =
      camera?.projection === 'canvas-2d' ? (camera.referenceSize ?? [1920, 1080]) : [1920, 1080];
    result.nodes.unshift({
      id: 'background',
      plane: 'world-background',
      ...background,
      bounds: background.bounds ?? { x: 0, y: 0, width, height },
    });
  }
  return result;
}

export function seedDefaultStageLights(nodes: readonly StageNodeData[]): StageNodeData[] {
  const ids = new Set(nodes.map((node) => node.id));
  const unique = (base: string) => {
    let id = base;
    for (let suffix = 2; ids.has(id); ++suffix) id = `${base}-${suffix}`;
    ids.add(id);
    return id;
  };
  return [
    ...nodes,
    {
      id: unique('default-ambient-light'),
      light: { kind: 'hemisphere', skyColor: '#b8d0ff', groundColor: '#38322e', intensity: 0.65 },
    },
    {
      id: unique('default-key-light'),
      transform: { rotationDeg: [-35, -45, 0] },
      light: { kind: 'directional', color: '#fff6e8', intensity: 1.8, castShadows: false },
    },
  ];
}

export function defaultStageData(
  space: StageData['space'] = 'canvas-2d',
  seedLights = true,
): StageData {
  return {
    kind: 'stage',
    space,
    nodes: (space === 'world-3d' && seedLights
      ? seedDefaultStageLights
      : (nodes: StageNodeData[]) => nodes)([
      space === 'world-3d'
        ? {
            id: 'camera',
            transform: { position: [0, 0, 4] },
            camera: { projection: 'perspective-3d', fovDeg: 50, near: 0.1, far: 100 },
          }
        : { id: 'camera', camera: { projection: 'canvas-2d', referenceSize: [1920, 1080] } },
    ]),
    outputs: [
      { camera: { compositionInstances: [], terminal: ['camera'] }, target: { kind: 'viewport' } },
    ],
  };
}

export function defaultCompositionData(): CompositionData {
  return { kind: 'composition', nodes: [] };
}
