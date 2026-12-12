import { authoringRecordSchemas } from '../project-schema/authoring-records';
import { parseRestrictedYamlDocument } from './restricted-yaml-source';
import { encodeStructuredYaml } from './structured-yaml-source';
import { annotatedYamlPaths } from './yaml-comment-impact';
import { convertYamlReferences } from './sparse-record-yaml-source';

/** Restricted YAML is a source spelling of the existing strict Variable record, not a new model. */
export const variableYamlSourceSchema = authoringRecordSchemas.variables.extend({
  data: authoringRecordSchemas.variables.shape.data
    .omit({ kind: true })
    .meta(authoringRecordSchemas.variables.shape.data.meta() ?? {}),
});

export function decodeVariableYaml(text: string): unknown {
  const value = convertYamlReferences(
    variableYamlSourceSchema,
    parseRestrictedYamlDocument(text).toJS(),
    'read',
  );
  return authoringRecordSchemas.variables.parse(variableYamlSourceSchema.parse(value));
}

export function encodeVariableYaml(
  value: unknown,
  previousText?: string,
  keepCommentedDefaults = false,
): string {
  const parsed = authoringRecordSchemas.variables.parse(value);
  const data: Record<string, unknown> = { type: parsed.data.type, value: parsed.data.value };
  if (parsed.data.nullable) data.nullable = true;
  if (parsed.data.scope !== 'global') data.scope = parsed.data.scope;
  if (parsed.data.enumValues !== undefined) data.enumValues = parsed.data.enumValues;
  const target = {
    id: parsed.id,
    label: parsed.label,
    ...(parsed.description !== undefined ? { description: parsed.description } : {}),
    data,
  };
  if (previousText !== undefined) {
    const previous = parseRestrictedYamlDocument(previousText).toJS() as {
      data?: Record<string, unknown>;
    };
    // Unchanged explicit defaults are authored intent; newly selected defaults become sparse.
    for (const key of ['nullable', 'scope'] as const) {
      if (
        previous.data &&
        Object.hasOwn(previous.data, key) &&
        (previous.data[key] === parsed.data[key] ||
          (keepCommentedDefaults && annotatedYamlPaths(previousText).has(`data.${key}`)))
      )
        data[key] = parsed.data[key];
    }
  }
  return encodeStructuredYaml(
    convertYamlReferences(variableYamlSourceSchema, target, 'write'),
    previousText,
  );
}

/** Explicit opt-in removal of the two Variable source defaults. */
export function stripVariableYamlDefaults(text: string): string {
  const before = decodeVariableYaml(text);
  const source = parseRestrictedYamlDocument(text).toJS() as { data: Record<string, unknown> };
  const annotated = annotatedYamlPaths(text);
  const data = { ...source.data };
  if (data.nullable === false && !annotated.has('data.nullable')) delete data.nullable;
  if (data.scope === 'global' && !annotated.has('data.scope')) delete data.scope;
  const result = encodeStructuredYaml({ ...source, data }, text);
  if (JSON.stringify(decodeVariableYaml(result)) !== JSON.stringify(before))
    throw new Error('Variable compaction changed normalized record data.');
  return result;
}
