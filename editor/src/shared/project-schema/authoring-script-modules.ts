import { z } from 'zod';
import type { AuthoringProject, AuthoringRecordBase } from './authoring-project';
import { luaExplicitDependenciesSchema } from './authoring-lua-analysis';

const strict = <T extends z.ZodRawShape>(shape: T) => z.object(shape).strict();

const scriptProjectPathSchema = z
  .string()
  .regex(/^scripts\/(?!\.{1,2}\/)(?!.*\/\.{1,2}\/)(?!.*\\)(?!.*\/\/)[^/].*\.lua$/);

export const scriptModuleSourceSchema = strict({
  kind: z.literal('project-file'),
  path: scriptProjectPathSchema,
});
export const scriptModuleDataSchema = strict({
  kind: z.literal('script-module'),
  source: scriptModuleSourceSchema,
  additionalDependencies: luaExplicitDependenciesSchema.optional(),
});
export type ScriptModuleData = z.infer<typeof scriptModuleDataSchema>;
export interface ScriptModuleSchemaDiagnostic {
  severity: 'error' | 'warning' | 'info';
  path: string;
  message: string;
  category?: string;
}

const diagnostic = (
  path: string,
  message: string,
  severity: ScriptModuleSchemaDiagnostic['severity'] = 'error',
): ScriptModuleSchemaDiagnostic => ({ path, message, severity, category: 'Scripts' });
export function parseScriptModuleData(value: unknown): ScriptModuleData | null {
  const parsed = scriptModuleDataSchema.safeParse(value);
  return parsed.success ? parsed.data : null;
}
export function defaultScriptModuleData(id: string): ScriptModuleData {
  return { kind: 'script-module', source: { kind: 'project-file', path: `scripts/${id}.lua` } };
}
export function validateScriptModuleData(
  _project: AuthoringProject,
  scriptId: string,
  record: AuthoringRecordBase,
): ScriptModuleSchemaDiagnostic[] {
  const base = `/scripts/${scriptId}/data`;
  const parsed = scriptModuleDataSchema.safeParse(record.data);
  if (!parsed.success)
    return parsed.error.issues.map((issue) =>
      diagnostic(`${base}/${issue.path.join('/')}`, issue.message),
    );
  return [];
}
