import { describe, expect, it } from 'vite-plus/test';
import { analyzeHookRegistry } from '../../shared/hook-registry-analysis';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { defaultRoomData, roomDataSchema } from '../../shared/project-schema/authoring-rooms';

function addScript(project: ReturnType<typeof createAuthoringProject>, id: string) {
  project.scripts[id] = {
    id,
    label: id,
    data: { kind: 'script-module', source: { kind: 'project-file', path: `scripts/${id}.lua` } },
  };
}

function addRoom(project: ReturnType<typeof createAuthoringProject>, id: string) {
  project.rooms[id] = { id, label: id, data: defaultRoomData(id) };
  return project.rooms[id].data;
}

describe('typed Hook Registry analysis', () => {
  it('admits Resolve and rejects retired Compose mappings', () => {
    const project = createAuthoringProject();
    const room = addRoom(project, 'foyer');
    addScript(project, 'room-hooks');
    const handler = {
      module: { $ref: { collection: 'scripts' as const, id: 'room-hooks' } },
      export: 'compose',
    };
    room.scriptHooks = [{ hook: 'resolve', handler }];
    expect(roomDataSchema.safeParse(room).success).toBe(true);
    expect(
      roomDataSchema.safeParse({ ...room, scriptHooks: [{ hook: 'compose', handler }] }).success,
    ).toBe(false);
    expect(analyzeHookRegistry(project).explain('resolve', 'foyer').winner).toMatchObject({
      capabilityProfile: 'room-composition',
      exportName: 'compose',
    });
  });
  it('resolves the exact Room mapping with Bootstrap source pending', () => {
    const project = createAuthoringProject();
    addScript(project, 'direct-hooks');
    const room = addRoom(project, 'foyer');
    room.scriptHooks.push({
      hook: 'before-enter',
      handler: {
        module: { $ref: { collection: 'scripts', id: 'direct-hooks' } },
        export: 'before_enter',
      },
    });

    const analysis = analyzeHookRegistry(project);
    expect(analysis.diagnostics).toEqual([]);
    expect(analysis.dynamicUncertainty).toBe(true);

    const exact = analysis.explain('before-enter', 'foyer');
    expect(exact.winner).toMatchObject({
      source: 'direct-definition',
      moduleId: 'direct-hooks',
      capabilityProfile: 'gameplay-effect',
    });
    expect(exact.fallbacks).toEqual([]);
  });

  it('reports duplicate Room hook mappings', () => {
    const project = createAuthoringProject();
    addScript(project, 'room-hooks');
    const room = addRoom(project, 'foyer');
    room.scriptHooks.push({
      hook: 'can-enter',
      handler: {
        module: { $ref: { collection: 'scripts', id: 'room-hooks' } },
        export: 'guard',
      },
    });

    room.scriptHooks.push(room.scriptHooks[0]!);
    const analysis = analyzeHookRegistry(project);
    expect(analysis.diagnostics).toContainEqual(
      expect.objectContaining({ code: 'script.duplicate_hook_mapping' }),
    );
    expect(analysis.explain('can-enter', 'foyer').winner).toBeUndefined();
    expect(analysis.explain('can-enter', 'foyer').conflicts).toHaveLength(2);
  });

  it('marks file-backed Bootstrap registration as uncertain', () => {
    const project = createAuthoringProject();
    addScript(project, 'room-hooks');

    const analysis = analyzeHookRegistry(project);
    expect(analysis.dynamicUncertainty).toBe(true);
    expect(analysis.explain('can-enter', 'foyer').dynamicUncertainty).toBe(true);
  });

  it('requires scriptHooks in the current authoring Room shape without a schema-version bump', () => {
    const room = defaultRoomData('Foyer');
    const legacyShape = { ...room } as Record<string, unknown>;
    delete legacyShape.scriptHooks;
    expect(roomDataSchema.safeParse(legacyShape).success).toBe(false);
    expect(roomDataSchema.safeParse(room).success).toBe(true);
  });
});
