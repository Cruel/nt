import { z } from 'zod';
import { layoutContractIdSchema } from './authoring-common';
import { desktopKeys, gamepadKeys } from './runtime-user-settings';

// Custom Controller actions are declarations, not persisted player overrides.
// The native compiled-project validator owns cross-action conflicts and reserved IDs.
export const projectInputActionsSchema = z.record(
  layoutContractIdSchema,
  z
    .object({
      keyboard: z
        .array(z.enum(desktopKeys.filter((key) => key !== 'f10' && !key.startsWith('wheel_'))))
        .max(2)
        .optional(),
      gamepad: z.array(z.enum(gamepadKeys)).max(2).optional(),
    })
    .strict(),
);
