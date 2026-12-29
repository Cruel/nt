import { z } from 'zod';
import { entityIdSchema } from './authoring-common';
import { localStageNodePathSchema } from './authoring-material-applications';
import { materialCurveValueSchema, type MaterialCurveStop } from './authoring-shaders';

const finite = z.number().finite();
const positive = finite.positive();
const vec3 = z.tuple([finite, finite, finite]);
const vec2 = z.tuple([finite, finite]);
const compositionName = z
  .string()
  .min(1)
  .regex(/^[^./~]+$/u);
const compositionType = z.enum([
  'boolean',
  'integer',
  'number',
  'string',
  'enum',
  'color',
  'vec2',
  'vec3',
  'asset',
  'animation',
  'material',
  'motion-track',
  'text-style',
]);
const compositionTypeFields = {
  type: compositionType,
  values: z.array(z.string().min(1)).min(1).optional(),
  allowedKinds: z
    .array(z.enum(['image', 'font', 'audio', 'video', 'text', 'data', 'binary', 'model']))
    .min(1)
    .optional(),
  allowedStyles: z.array(entityIdSchema).min(1).optional(),
};
export const compositionInputTypeSchema = z.object(compositionTypeFields).strict();
export const compositionSignalsSchema = z.record(
  compositionName,
  z.record(compositionName, compositionInputTypeSchema),
);
export const compositionSurfaceExportSchema = z
  .object({
    node: localStageNodePathSchema,
    export: compositionName.optional(),
  })
  .strict();
export const compositionSurfacesSchema = z.record(compositionName, compositionSurfaceExportSchema);
const colorString = z.string().regex(/^#[0-9a-fA-F]{6}([0-9a-fA-F]{2})?$/u);
export type CompositionResponseEndpoint =
  | number
  | [number, number]
  | [number, number, number]
  | string;
export type CompositionResponseEndpointKind = 'number' | 'vec2' | 'vec3' | 'color';
export type CompositionResponseRange =
  | [number, number]
  | [[number, number], [number, number]]
  | [[number, number, number], [number, number, number]]
  | [string, string];
export interface CompositionResponseMapping {
  input: string;
  from: [number, number];
  to: CompositionResponseRange;
  curve?: MaterialCurveStop[];
}
export type CompositionBinding = string | CompositionResponseMapping;

export function compositionBindingInput(binding: CompositionBinding): string {
  return typeof binding === 'string' ? binding : binding.input;
}

export function compositionResponseEndpointKind(
  endpoint: CompositionResponseEndpoint,
): CompositionResponseEndpointKind {
  if (typeof endpoint === 'number') return 'number';
  if (typeof endpoint === 'string') return 'color';
  return endpoint.length === 2 ? 'vec2' : 'vec3';
}

export const compositionResponseMappingSchema = z
  .object({
    input: compositionName,
    from: z.tuple([finite, finite]),
    to: z.union([
      z.tuple([finite, finite]),
      z.tuple([vec2, vec2]),
      z.tuple([vec3, vec3]),
      z.tuple([colorString, colorString]),
    ]),
    curve: materialCurveValueSchema.optional(),
  })
  .strict();

export const compositionBindingSchema = z.union([
  compositionName,
  compositionResponseMappingSchema,
]);
export const compositionBindingsSchema = z.record(z.string().min(1), compositionBindingSchema);
export const motionTrackRefSchema = z
  .object({
    $ref: z.object({ collection: z.literal('motion-tracks'), id: entityIdSchema }).strict(),
  })
  .strict();

export const compositionPropertySourceSchema = z
  .object({ kind: z.literal('property'), property: entityIdSchema })
  .strict();
export type CompositionPropertySource = z.infer<typeof compositionPropertySourceSchema>;

export function isCompositionPropertySource(value: unknown): value is CompositionPropertySource {
  return compositionPropertySourceSchema.safeParse(value).success;
}

function compositionContractSchemas<R extends z.ZodType>(reference: R) {
  const value = z.union([z.boolean(), finite, z.string(), vec2, vec3, reference]);
  const declaration = z
    .object({
      ...compositionTypeFields,
      default: value,
      label: z.string().optional(),
      group: z.string().optional(),
      min: finite.optional(),
      max: finite.optional(),
      step: positive.optional(),
      viewportHandle: z.boolean().optional(),
    })
    .strict();
  return {
    values: z.record(compositionName, value),
    // Only a mount on a Stage may read a Property, which is always a Global one.
    mountValues: z.record(compositionName, z.union([value, compositionPropertySourceSchema])),
    inputs: z.record(compositionName, declaration),
    emission: z
      .object({
        name: compositionName,
        payload: z.record(
          compositionName,
          z.union([
            z.object({ literal: value }).strict(),
            z.object({ input: compositionName }).strict(),
          ]),
        ),
      })
      .strict(),
  };
}
// Unlike statically collection-qualified fields, these values need their
// explicit collection discriminator in YAML. A bare string is a literal.
const compositionResourceReference = z
  .object({
    $ref: z
      .object({
        collection: z.enum(['assets', 'animations', 'materials', 'motion-tracks']),
        id: entityIdSchema,
      })
      .strict(),
  })
  .strict();
const wireRef = <T extends string>(kind: T) =>
  z.object({ kind: z.literal(kind), id: entityIdSchema }).strict();
// Text Styles are keys in the root Typography registry, not record collections.
const textStyleReference = wireRef('text-style');
export const compositionSchemas = compositionContractSchemas(
  z.union([compositionResourceReference, textStyleReference]),
);
export const compiledCompositionSchemas = compositionContractSchemas(
  z.union([
    wireRef('asset'),
    wireRef('animation'),
    wireRef('material'),
    wireRef('motion-track'),
    textStyleReference,
  ]),
);
