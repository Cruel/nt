import { z } from 'zod';
import { textContentSchema, type TextContent } from '../project-schema/authoring-flow';
import { namedMessageKeySchema } from '../project-schema/authoring-localization';
import { luaExplicitDependencyTargetSchema } from '../project-schema/authoring-lua-analysis';
import { stageTextContentSchema } from '../project-schema/authoring-spatial';

const active = z.literal('active-text');
export const stageTextYamlSchema = z.union([
  z.string(),
  z.strictObject({ text: z.string(), markup: active }),
  z.strictObject({ localized: namedMessageKeySchema, markup: active.optional() }),
]);
export const textYamlSchema = z.union([
  ...stageTextYamlSchema.options,
  z.strictObject({
    lua: z.string().min(1),
    markup: active.optional(),
    additionalDependencies: z
      .strictObject({
        targets: z.array(luaExplicitDependencyTargetSchema).min(1),
      })
      .optional(),
  }),
]);

export function textYamlContract(schema: z.ZodType) {
  if (schema === textContentSchema) return textYamlSchema;
  if (schema === stageTextContentSchema) return stageTextYamlSchema;
}

export function expandYamlText(value: z.infer<typeof textYamlSchema>) {
  if (typeof value === 'string')
    return { source: { kind: 'inline', text: value }, markup: 'plain' };
  const markup = value.markup ?? 'plain';
  if ('text' in value) return { source: { kind: 'inline', text: value.text }, markup };
  if ('localized' in value) return { source: { kind: 'localized', key: value.localized }, markup };
  return {
    source: {
      kind: 'lua-expression',
      source: value.lua,
      additionalDependencies: value.additionalDependencies ?? { targets: [] },
    },
    markup,
  };
}

export function compactYamlText({ source, markup }: TextContent): z.infer<typeof textYamlSchema> {
  if (source.kind === 'inline')
    return markup === 'plain' ? source.text : { text: source.text, markup };
  const mode = markup === 'active-text' ? { markup } : {};
  if (source.kind === 'localized') return { localized: source.key, ...mode };
  const additionalDependencies = source.additionalDependencies;
  return {
    lua: source.source,
    ...mode,
    ...(additionalDependencies?.targets.length ? { additionalDependencies } : {}),
  };
}
