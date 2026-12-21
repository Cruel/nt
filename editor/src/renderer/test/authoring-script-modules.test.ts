import { describe, expect, it } from 'vite-plus/test';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import {
  defaultScriptModuleData,
  scriptModuleSourceSchema,
  validateScriptModuleData,
} from '../../shared/project-schema/authoring-script-modules';

describe('authoring script modules', () => {
  it('creates file-backed modules with an ID-specific path', () => {
    expect(defaultScriptModuleData('shared')).toEqual({
      kind: 'script-module',
      source: { kind: 'project-file', path: 'scripts/shared.lua' },
    });
    expect(createAuthoringProject().scripts.bootstrap?.data.source).toEqual({
      kind: 'project-file',
      path: 'scripts/bootstrap.lua',
    });
  });

  it.each(['scripts/../module.lua', 'scripts/nested/../module.lua', 'scripts/./module.lua'])(
    'rejects non-normalized source path %s',
    (path) =>
      expect(scriptModuleSourceSchema.safeParse({ kind: 'project-file', path }).success).toBe(
        false,
      ),
  );

  it('rejects persisted inline Lua', () => {
    expect(
      validateScriptModuleData(createAuthoringProject(), 'legacy', {
        id: 'legacy',
        label: 'Legacy',
        data: { kind: 'script-module', source: { kind: 'inline-lua', source: 'return {}' } },
      }),
    ).not.toEqual([]);
  });

  it('accepts contained project-file modules and rejects obsolete asset-backed shapes', () => {
    const project = createAuthoringProject();
    const projectFile = {
      kind: 'script-module' as const,
      source: { kind: 'project-file' as const, path: 'scripts/boot.lua' },
    };
    expect(
      validateScriptModuleData(project, 'boot', {
        id: 'boot',
        label: 'Boot',
        data: projectFile,
      }),
    ).toEqual([]);

    const obsolete = {
      kind: 'script-module',
      source: { kind: 'asset', asset: { $ref: { collection: 'assets', id: 'legacy' } } },
    };
    expect(
      validateScriptModuleData(project, 'boot', {
        id: 'boot',
        label: 'Boot',
        data: obsolete,
      }),
    ).not.toEqual([]);
  });
});
