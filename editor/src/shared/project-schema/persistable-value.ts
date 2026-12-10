import { z } from 'zod';

export type LayoutPersistableValue =
  | null
  | boolean
  | number
  | string
  | LayoutPersistableValue[]
  | { [key: string]: LayoutPersistableValue };

export const layoutPersistableValueSchema: z.ZodType<LayoutPersistableValue> = z
  .lazy(() =>
    z.union([
      z.null(),
      z.boolean(),
      z.number().finite(),
      z.string(),
      z.array(layoutPersistableValueSchema),
      z.record(z.string().min(1), layoutPersistableValueSchema),
    ]),
  )
  .meta({ title: 'LayoutPersistableValue' });
