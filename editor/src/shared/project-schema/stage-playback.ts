import { z } from 'zod';
import { nativeOperation } from './native-schema-operations';

const index = z.number().int().min(0).max(4294967295);
export const stagePlaybackCommandSchema = z.discriminatedUnion('action', [
  z.strictObject({ action: z.literal('play') }),
  z.strictObject({ action: z.literal('pause') }),
  z.strictObject({ action: z.literal('resume') }),
  z.strictObject({ action: z.literal('stop') }),
  z.strictObject({ action: z.literal('restart') }),
  z.strictObject({ action: z.literal('seek'), timeMs: z.number().finite().min(0) }),
  z.strictObject({ action: z.literal('seek-frame'), frame: index }),
  z.strictObject({ action: z.literal('set-speed'), speed: z.number().finite().positive().max(64) }),
  z.strictObject({ action: z.literal('set-loop'), loop: z.boolean() }),
  nativeOperation(
    'animation.source-range',
    z
      .strictObject({ action: z.literal('set-range'), startMs: index, endMs: index })
      .refine((v) => v.startMs < v.endMs, { path: ['endMs'], message: 'End must follow start.' }),
  ),
]);
