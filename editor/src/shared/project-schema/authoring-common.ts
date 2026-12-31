import { z } from 'zod';

export const entityIdPattern = /^[a-z][a-z0-9]*(?:-[a-z0-9]+)*$/;
export const layoutContractIdPattern = /^[a-z][a-z0-9]*(?:[-_][a-z0-9]+)*$/;

export const entityIdSchema = z
  .string()
  .regex(
    entityIdPattern,
    'ID must be lowercase kebab-case, start with a letter, and contain only letters, numbers, and hyphens.',
  )
  .meta({ title: 'EntityId' });

export const layoutContractIdSchema = z
  .string()
  .regex(
    layoutContractIdPattern,
    'Layout contract IDs must start with a lowercase letter and contain only lowercase letters, numbers, hyphens, and underscores.',
  )
  .meta({ title: 'LayoutContractId' });

export type JsonValue =
  | null
  | boolean
  | number
  | string
  | JsonValue[]
  | { [key: string]: JsonValue };

export const jsonValueSchema: z.ZodType<JsonValue> = z
  .lazy(() =>
    z.union([
      z.null(),
      z.boolean(),
      z.number().finite(),
      z.string(),
      z.array(jsonValueSchema),
      z.record(z.string(), jsonValueSchema),
    ]),
  )
  .meta({ title: 'JsonValue' });

export type EntityId = z.infer<typeof entityIdSchema>;
export type LayoutContractId = z.infer<typeof layoutContractIdSchema>;

export function isValidEntityId(value: string): boolean {
  return entityIdPattern.test(value);
}

export function isValidLayoutContractId(value: string): boolean {
  return layoutContractIdPattern.test(value);
}

/** Character Expression intensity. Absent means 1, or keeps the current one in a sparse update. */
export const expressionWeightSchema = z.number().finite().min(0).max(1).optional();
