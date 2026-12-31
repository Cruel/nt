import { z } from 'zod';
import { entityIdSchema } from './authoring-common';
import { localeIdSchema } from './authoring-localization';
import { materialApplicationSchema } from './authoring-material-applications';

const strict = <T extends z.ZodRawShape>(shape: T) => z.object(shape).strict();

export const fontFamilyIdSchema = entityIdSchema;
export const textStyleIdSchema = entityIdSchema;
const fontAssetRefSchema = strict({
  $ref: strict({ collection: z.literal('assets'), id: entityIdSchema }),
});
const colorSchema = z.string().regex(/^#(?:[0-9a-fA-F]{3}|[0-9a-fA-F]{6}|[0-9a-fA-F]{8})$/);
const sizeSchema = z.number().finite().min(4).max(512);
const lineHeightSchema = z.number().finite().positive();
const spacingSchema = z.number().finite();

export const fontFamilySchema = strict({
  regular: fontAssetRefSchema,
  bold: fontAssetRefSchema.optional(),
  italic: fontAssetRefSchema.optional(),
  boldItalic: fontAssetRefSchema.optional(),
  syntheticStyles: z.boolean().default(true),
});

export const textStyleLocaleOverrideSchema = strict({
  fontFamily: fontFamilyIdSchema.optional(),
  sizeScale: z.number().finite().positive().optional(),
  lineHeight: lineHeightSchema.optional(),
  letterSpacing: spacingSchema.optional(),
});

export const speechBlipConfigSchema = strict({
  asset: fontAssetRefSchema,
  gain: z.number().finite().min(0).max(1).default(1),
  cadenceGraphemes: z.number().int().min(1).max(64).default(1),
  minIntervalMs: z.number().int().min(0).max(5000).default(45),
  pitchJitter: z.number().finite().min(0).max(0.5).default(0.05),
  skipWhitespace: z.boolean().default(true),
  skipPunctuation: z.boolean().default(true),
});

export const speechBlipOverrideSchema = z.union([
  strict({ enabled: z.literal(false) }),
  speechBlipConfigSchema,
]);

export const textStyleSchema = strict({
  extends: textStyleIdSchema.optional(),
  fontFamily: fontFamilyIdSchema.optional(),
  size: sizeSchema.optional(),
  color: colorSchema.optional(),
  lineHeight: lineHeightSchema.optional(),
  letterSpacing: spacingSchema.optional(),
  openTypeFeatures: z
    .record(z.string().regex(/^[\x20-\x7e]{4}$/), z.number().int().min(0).max(0xffffffff))
    .optional(),
  outline: strict({
    color: colorSchema,
    size: z.number().finite().min(0).max(6),
  }).optional(),
  shadow: strict({
    color: colorSchema,
    offset: strict({ x: spacingSchema, y: spacingSchema }),
    softness: z.number().finite().nonnegative(),
  }).optional(),
  glow: strict({
    color: colorSchema,
    radius: z.number().finite().min(0).max(6),
    intensity: z.number().finite().nonnegative(),
  }).optional(),
  material: materialApplicationSchema.optional(),
  speechBlip: speechBlipConfigSchema.optional(),
  localeOverrides: z.record(localeIdSchema, textStyleLocaleOverrideSchema).optional(),
});

export const authoringTypographySchema = strict({
  defaultFontFamily: fontFamilyIdSchema.optional(),
  defaultStyle: textStyleIdSchema.optional(),
  fallbackFontStack: z.array(fontFamilyIdSchema).default([]),
  fontFamilies: z.record(fontFamilyIdSchema, fontFamilySchema).default({}),
  styles: z.record(textStyleIdSchema, textStyleSchema).default({}),
});

export type AuthoringTypography = z.infer<typeof authoringTypographySchema>;
export type FontFamily = z.infer<typeof fontFamilySchema>;
export type TextStyle = z.infer<typeof textStyleSchema>;
export type SpeechBlipConfig = z.infer<typeof speechBlipConfigSchema>;
export type SpeechBlipOverride = z.infer<typeof speechBlipOverrideSchema>;
