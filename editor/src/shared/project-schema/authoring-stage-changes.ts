import { z } from 'zod';
import { entityIdSchema } from './authoring-common';

// The Stage changes that Scene Events and Dialogue cues share. Each host adds its own identity
// fields to the shape and applies the matching refinement.

const strict = <T extends z.ZodRawShape>(shape: T) => z.object(shape).strict();

export const sceneMaterialEasingValues = ['linear', 'ease-in', 'ease-out', 'ease-in-out'] as const;
export const scenePresentationOwnerValues = [
  'invocation',
  'active-room',
  'runtime-session',
] as const;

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
export const stageTransformChangeShape = {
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
};
export function refineStageTransformChange(
  value: z.output<z.ZodObject<typeof stageTransformChangeShape>>,
  ctx: z.RefinementCtx,
) {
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
}

export const cameraLensChangeShape = {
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
};
export function refineCameraLensChange(
  value: z.output<z.ZodObject<typeof cameraLensChangeShape>>,
  ctx: z.RefinementCtx,
) {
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
}

export const cameraSelectionOwnerValues = [
  'invocation',
  'active-room',
  'continuous',
  'runtime-session',
] as const;
export const stageCameraSelectionShape = {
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
    .describe('How long the selection lasts. It ends with this owner or when the Stage unmounts.'),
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
};
export function refineStageCameraSelection(
  value: z.output<z.ZodObject<typeof stageCameraSelectionShape>>,
  ctx: z.RefinementCtx,
) {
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
}

const instantTiming = {
  durationMs: 0,
  easing: 'linear',
  clock: 'gameplay',
  skippable: true,
  await: false,
} as const;

export function defaultStageTransformChange(): z.output<
  z.ZodObject<typeof stageTransformChangeShape>
> {
  return {
    owner: 'active-room',
    target: { slotId: 'default', address: { compositionInstances: [], terminal: ['node'] } },
    set: { position: [0, 0, 0] },
    clear: [],
    resetAll: false,
    ...instantTiming,
  };
}
export function defaultCameraLensChange(): z.output<z.ZodObject<typeof cameraLensChangeShape>> {
  return {
    owner: 'active-room',
    target: { slotId: 'default', address: { compositionInstances: [], terminal: ['camera'] } },
    clear: true,
    ...instantTiming,
  };
}
export function defaultStageCameraSelection(): z.output<
  z.ZodObject<typeof stageCameraSelectionShape>
> {
  return {
    owner: 'active-room',
    target: { slotId: 'default' },
    selectionOwner: 'invocation',
    camera: { compositionInstances: [], terminal: ['camera'] },
    ...instantTiming,
  };
}
