import { z } from 'zod';

export const shaderRoleValues = [
  'engine-2d',
  'active-text',
  'rmlui-decorator',
  'rmlui-filter',
  'postprocess',
  'hotspot-overlay',
  'transition',
  'engine-3d',
  'simulation',
  'particle-process',
  'particle-draw',
] as const;
export const shaderStageValues = ['vertex', 'fragment'] as const;
export const shaderUniformTypeValues = [
  'float',
  'vec2',
  'vec3',
  'vec4',
  'color',
  'int',
  'bool',
  'curve',
  'gradient',
] as const;
export const shaderInputBindingValues = [
  'engine.time',
  'engine.local_pointer',
  'engine.local_pointer_state',
  'engine.paint_dimensions',
  'engine.reference_to_world_raster_scale',
  'engine.context_logical_to_raster_scale',
  'engine.viewport_pixel_dimensions',
  'engine.pointer_position',
  'engine.pointer_valid',
  'rmlui.media_query_resolution',
  'engine.premultiplied_textures',
  'engine.hotspot_bounds',
  'engine.hotspot_hovered',
  'engine.hotspot_pressed',
  'engine.hotspot_image_dimensions',
  'engine.hotspot_mask_dimensions',
  'engine.transition_progress',
] as const;
export const shaderSamplerBindingValues = [
  'engine.hotspot_image',
  'engine.hotspot_mask',
  'engine.transition_source',
  'engine.transition_target',
] as const;

export type ShaderRole = (typeof shaderRoleValues)[number];
export type ShaderStage = (typeof shaderStageValues)[number];
export type ShaderUniformType = (typeof shaderUniformTypeValues)[number];
export type ShaderInputBinding = (typeof shaderInputBindingValues)[number];
export type ShaderSamplerBinding = (typeof shaderSamplerBindingValues)[number];

/** Values of one scalar, vector or color, which can change while the game runs. */
export const plainShaderUniformValueSchema = z.union([
  z.null(),
  z.number().finite(),
  z.boolean(),
  z.tuple([z.number().finite(), z.number().finite()]),
  z.tuple([z.number().finite(), z.number().finite(), z.number().finite()]),
  z.tuple([z.number().finite(), z.number().finite(), z.number().finite(), z.number().finite()]),
  z
    .object({
      r: z.number().finite(),
      g: z.number().finite(),
      b: z.number().finite(),
      a: z.number().finite(),
    })
    .strict(),
]);

export const MATERIAL_LUT_MAX_STOPS = 16;
export const MATERIAL_CURVE_MAX_MAGNITUDE = 16_777_216;
export const materialCurveModeValues = ['linear', 'smooth'] as const;
const lutPositionSchema = z.number().min(0).max(1).describe('Position from 0 to 1.');
export const materialCurveStopSchema = z
  .object({
    t: lutPositionSchema,
    value: z.number().min(-MATERIAL_CURVE_MAX_MAGNITUDE).max(MATERIAL_CURVE_MAX_MAGNITUDE),
    mode: z.enum(materialCurveModeValues).describe('How the curve reaches the next stop.'),
  })
  .strict();
const unitChannelSchema = z.number().min(0).max(1);
export const materialGradientStopSchema = z
  .object({
    t: lutPositionSchema,
    rgba: z
      .tuple([unitChannelSchema, unitChannelSchema, unitChannelSchema, unitChannelSchema])
      .describe('Straight-alpha sRGB color. Colors blend in linear light.'),
  })
  .strict();
export const materialCurveValueSchema = z
  .array(materialCurveStopSchema)
  .min(1)
  .max(MATERIAL_LUT_MAX_STOPS);
export const materialGradientValueSchema = z
  .array(materialGradientStopSchema)
  .min(1)
  .max(MATERIAL_LUT_MAX_STOPS);

export const shaderUniformValueSchema = z
  .union([
    ...plainShaderUniformValueSchema.options,
    materialCurveValueSchema,
    materialGradientValueSchema,
  ])
  .meta({ title: 'ShaderUniformValue' });

/** Editor/runtime semantics decorating a compiler-reflected uniform. */
export const shaderUniformDataSchema = z
  .object({
    name: z.string().min(1),
    type: z.enum(shaderUniformTypeValues),
    default: shaderUniformValueSchema.optional(),
    range: z.tuple([z.number(), z.number()]).optional(),
    label: z.string().optional(),
    binding: z.enum(shaderInputBindingValues).nullable().optional(),
  })
  .strict();

/** Editor/runtime semantics decorating a compiler-reflected sampled image. */
export const shaderSamplerDataSchema = z
  .object({
    name: z.string().min(1),
    type: z.literal('texture2d').default('texture2d'),
    binding: z.enum(shaderSamplerBindingValues).nullable().optional(),
  })
  .strict();

export type ShaderUniformValue = z.infer<typeof shaderUniformValueSchema>;
export type PlainShaderUniformValue = z.infer<typeof plainShaderUniformValueSchema>;
export type MaterialCurveStop = z.infer<typeof materialCurveStopSchema>;
export type MaterialGradientStop = z.infer<typeof materialGradientStopSchema>;
export const materialLutTypeValues = ['curve', 'gradient'] as const;
export type MaterialLutType = (typeof materialLutTypeValues)[number];

export function isMaterialLutType(type: string | undefined): type is MaterialLutType {
  return type === 'curve' || type === 'gradient';
}

export function defaultMaterialLutValue(type: 'curve'): MaterialCurveStop[];
export function defaultMaterialLutValue(type: 'gradient'): MaterialGradientStop[];
export function defaultMaterialLutValue(
  type: MaterialLutType,
): MaterialCurveStop[] | MaterialGradientStop[];
export function defaultMaterialLutValue(
  type: MaterialLutType,
): MaterialCurveStop[] | MaterialGradientStop[] {
  return type === 'curve'
    ? [
        { t: 0, value: 0, mode: 'linear' },
        { t: 1, value: 1, mode: 'linear' },
      ]
    : [
        { t: 0, rgba: [0, 0, 0, 1] },
        { t: 1, rgba: [1, 1, 1, 1] },
      ];
}
export type ShaderColorValue = { r: number; g: number; b: number; a: number };
export type ShaderUniformData = z.infer<typeof shaderUniformDataSchema>;

export function normalizedShaderColorValue(value: PlainShaderUniformValue): ShaderColorValue {
  if (Array.isArray(value) && value.length === 4)
    return { r: value[0], g: value[1], b: value[2], a: value[3] };
  return value as ShaderColorValue;
}
export type ShaderSamplerData = z.infer<typeof shaderSamplerDataSchema>;

export const defaultVertexShaderSource = `$input a_position, a_texcoord0, a_color0
$output v_texcoord0, v_color0

#include "bgfx_shader.sh"

void main()
{
    gl_Position = mul(u_modelViewProj, vec4(a_position.xy, 0.0, 1.0));
    v_texcoord0 = a_texcoord0;
    v_color0 = a_color0;
}
`;

export const defaultFragmentShaderSource = `$input v_texcoord0, v_color0

#include "bgfx_shader.sh"
#include "noveltea_shader.sc"

uniform vec4 u_tint;

void main()
{
    gl_FragColor = noveltea_premultiply_alpha(v_color0 * u_tint);
}
`;

export function canonicalRuntimeShaderOutputPath(path: string): string | null {
  if (
    !path.startsWith('project:/shaders/derived/') ||
    path.includes('\\') ||
    path
      .slice('project:/'.length)
      .split('/')
      .some((part) => !part || part === '.' || part === '..')
  )
    return null;
  return path;
}

export function compiledShaderFetchProjectRelativePath(runtimePath: string): string | null {
  const logicalPath = canonicalRuntimeShaderOutputPath(runtimePath);
  return logicalPath ? `.noveltea/build/${logicalPath.slice('project:/'.length)}` : null;
}

export function isUniformValueCompatible(type: ShaderUniformType, value: unknown): boolean {
  if (value === null || value === undefined) return true;
  switch (type) {
    case 'curve':
    case 'gradient': {
      const parsed = (
        type === 'curve' ? materialCurveValueSchema : materialGradientValueSchema
      ).safeParse(value);
      // Equal positions are allowed: they author a hard step.
      return (
        parsed.success &&
        parsed.data.every((stop, index, stops) => index === 0 || stops[index - 1].t <= stop.t)
      );
    }
    case 'float':
      return typeof value === 'number' && Number.isFinite(value);
    case 'int':
      return (
        typeof value === 'number' &&
        Number.isInteger(value) &&
        value >= -16_777_216 &&
        value <= 16_777_216
      );
    case 'bool':
      return typeof value === 'boolean';
    case 'vec2':
      return Array.isArray(value) && value.length === 2 && value.every(Number.isFinite);
    case 'vec3':
      return Array.isArray(value) && value.length === 3 && value.every(Number.isFinite);
    case 'vec4':
      return Array.isArray(value) && value.length === 4 && value.every(Number.isFinite);
    case 'color':
      return (
        (Array.isArray(value) && value.length === 4 && value.every(Number.isFinite)) ||
        (!!value &&
          typeof value === 'object' &&
          ['r', 'g', 'b', 'a'].every(
            (key) =>
              typeof (value as Record<string, unknown>)[key] === 'number' &&
              Number.isFinite((value as Record<string, number>)[key]),
          ))
      );
  }
}
