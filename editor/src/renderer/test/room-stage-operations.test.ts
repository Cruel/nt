import { describe, expect, it } from 'vite-plus/test';
import { extractInlineStagePatches } from '@/project/room-stage-operations';
import { applyJsonPatch } from '@/project/json-patch';
import { toJsonValue } from '@/project/json-value';
import { buildAutoCommitPlan } from '@/project/structural-command-persistence';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { defaultRoomData } from '../../shared/project-schema/authoring-rooms';
import { defaultStageData } from '../../shared/project-schema/authoring-spatial';
import { structuredMessages } from '../../shared/authoring-structured-messages';
import { spatialEditOwner } from '@/project/spatial-edit-owner';

function fixture() {
  const project = createAuthoringProject();
  const room = defaultRoomData('Hall');
  room.stages = [
    {
      inline: {
        id: 'foreground',
        space: 'canvas-2d',
        nodes: [
          { id: 'camera', camera: { projection: 'canvas-2d' } },
          {
            id: 'floor',
            dropSurface: { kind: 'canvas-region', bounds: { x: 0, y: 0, width: 10, height: 10 } },
          },
        ],
      },
      camera: 'camera',
    },
  ];
  room.dropSurfaces = [
    { slotId: 'foreground', node: { compositionInstances: [], terminal: ['floor'] } },
  ];
  room.regionBindings = [
    {
      slotId: 'foreground',
      node: { compositionInstances: [], terminal: ['floor'] },
      regionId: 'floor',
      target: { kind: 'none' },
    },
  ];
  const mount = room.stages[0]!;
  if ('inline' in mount)
    mount.inline.nodes[1]!.inputRegion = {
      shape: 'rect',
      rect: { x: 0, y: 0, width: 10, height: 10 },
    };
  project.rooms.hall = { id: 'hall', label: 'Hall', data: room };
  return project;
}

const payload = { roomId: 'hall', slotId: 'foreground', stageId: 'hall-foreground' };

describe('Extract to Standalone Stage', () => {
  it('uses a classified multi-owner structural plan with reversible baseline patches', () => {
    const project = fixture();
    const document = toJsonValue(project);
    const result = extractInlineStagePatches(document, payload);
    expect(result.diagnostics).toEqual([]);
    const changed = applyJsonPatch(document, result.patches).document;
    expect(changed).toMatchObject({
      stages: {
        'hall-foreground': {
          id: 'hall-foreground',
          data: { kind: 'stage', continuity: 'room-local' },
        },
      },
      rooms: {
        hall: {
          data: {
            stages: [
              {
                slotId: 'foreground',
                stage: { $ref: { collection: 'stages', id: 'hall-foreground' } },
                camera: 'camera',
              },
            ],
            dropSurfaces: project.rooms.hall!.data.dropSurfaces,
            regionBindings: project.rooms.hall!.data.regionBindings,
          },
        },
      },
    });
    const plan = buildAutoCommitPlan({
      commandType: 'room.extractInlineStage',
      originSaveUnitId: 'structure:rooms',
      savedDocument: document,
      workingDocument: document,
      patches: result.patches,
      affectedPaths: result.affectedPaths ?? [],
      payload,
    });
    expect(plan.status).toBe('planned');
    if (plan.status !== 'planned') throw new Error('Expected structural auto-commit.');
    expect(plan.plan.unsafeRebasePolicy).toBe('reject-command');
    expect(applyJsonPatch(changed, plan.plan.inverseBaselinePatches).document).toEqual(document);
    expect(applyJsonPatch(document, plan.plan.forwardBaselinePatches).document).toEqual(changed);
  });

  it('rejects collisions, missing slots, and non-inline mounts', () => {
    const project = fixture();
    project.stages[payload.stageId] = {
      id: payload.stageId,
      label: 'Existing',
      data: defaultStageData(),
    };
    expect(extractInlineStagePatches(project, payload).patches).toEqual([]);
    expect(
      extractInlineStagePatches(project, { ...payload, stageId: 'another', slotId: 'missing' })
        .patches,
    ).toEqual([]);
    project.rooms.hall!.data.stages = [
      { slotId: 'foreground', stage: { $ref: { collection: 'stages', id: payload.stageId } } },
    ];
    expect(extractInlineStagePatches(project, { ...payload, stageId: 'another' }).patches).toEqual(
      [],
    );
  });

  it('keeps structured Message IDs stable after reordering and extraction', () => {
    const project = fixture();
    const inline = project.rooms.hall!.data.stages![0]!;
    if (!('inline' in inline)) throw new Error('Expected inline fixture.');
    inline.inline.nodes.push({
      id: 'note',
      text: {
        content: { markup: 'plain', source: { kind: 'inline', text: 'Caption' } },
        bounds: { x: 0, y: 0, width: 20, height: 10 },
      },
    });
    const find = (value: typeof project) =>
      structuredMessages(value).find((item) => item.source === 'Caption')!;
    const before = find(project);
    expect(before.path).toBe('/rooms/hall/data/stages/@foreground/inline/nodes/@note/text/content');
    project.rooms.hall!.data.stages!.unshift({
      inline: { id: 'other', space: 'canvas-2d', nodes: [] },
    });
    const reordered = structuredClone(project);
    expect(find(reordered).id).toBe(before.id);
    expect(spatialEditOwner(reordered, 'stages', 'room:hall:foreground')?.dataPath).toEqual([
      'rooms',
      'hall',
      'data',
      'stages',
      '1',
      'inline',
    ]);
    const operation = extractInlineStagePatches(reordered, payload);
    expect(operation.diagnostics).toEqual([]);
    const changed = applyJsonPatch(toJsonValue(reordered), operation.patches)
      .document as unknown as typeof project;
    expect(find(changed).id).toBe(before.id);
    expect(find(changed).path).toBe('/stages/hall-foreground/data/nodes/@note/text/content');
  });
});
