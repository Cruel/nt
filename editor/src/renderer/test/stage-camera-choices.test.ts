import { describe, expect, it } from 'vite-plus/test';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import {
  defaultSceneData,
  defaultSceneStep,
  sceneStepDataSchema,
  type SceneData,
} from '../../shared/project-schema/authoring-scenes';
import { defaultStageData } from '../../shared/project-schema/authoring-spatial';
import {
  stageCameraIssues,
  stageCameraSlots,
  type StageCameraStep,
} from '../editors/scenes/stage-camera-choices';

const address = (id: string) => ({ compositionInstances: [], terminal: [id] });
const step = (fields: Partial<StageCameraStep>): StageCameraStep => ({
  ...(defaultSceneStep('set-stage-camera') as StageCameraStep),
  owner: 'runtime-session',
  target: { slotId: 'main' },
  camera: address('wide') as never,
  ...fields,
});

describe('set-stage-camera', () => {
  it.each([
    ['a Camera and clear', { clear: true }],
    ['neither', { camera: undefined }],
    ['a false clear', { camera: undefined, clear: false }],
    ['a private Camera', { camera: { compositionInstances: [['a']], terminal: ['b'] } }],
    ['a Room selection on a Session mount', { selectionOwner: 'active-room' }],
    [
      'a Session selection on a Room mount',
      { owner: 'active-room', selectionOwner: 'runtime-session' },
    ],
  ])('rejects %s', (_name, fields) => {
    expect(sceneStepDataSchema.safeParse(step(fields as never)).success).toBe(false);
  });

  it('reports each field that no known Stage in the slot accepts', () => {
    const project = createAuthoringProject();
    const stage = defaultStageData();
    stage.nodes = [{ id: 'wide', camera: { projection: 'perspective-3d' } as never }];
    stage.outputs = [
      { camera: address('wide'), target: { kind: 'surface', surface: 'monitor' } },
    ] as unknown as typeof stage.outputs;
    project.stages.wall = { id: 'wall', label: 'Wall', data: stage };
    project.sessionStages = [
      { slotId: 'main', stage: { $ref: { collection: 'stages', id: 'wall' } } },
    ];
    const issues = (fields: Partial<StageCameraStep>, stageKind?: SceneData['stage']) => {
      const scene = { ...defaultSceneData('Opening'), ...(stageKind ? { stage: stageKind } : {}) };
      const value = step(fields);
      return [...stageCameraIssues(scene, value, stageCameraSlots(project, scene, value.owner))];
    };
    const monitor = { slotId: 'main', output: 'monitor' };
    expect(issues({ target: monitor })).toEqual([]);
    // Without a viewport the output must be named.
    expect(issues({})).toEqual(['output']);
    expect(issues({ target: { slotId: 'main', output: 'gone' } })).toEqual(['output']);
    expect(issues({ target: monitor, camera: address('gone') as never })).toEqual(['camera']);
    expect(issues({ target: { slotId: 'gone' } })).toEqual(['mount']);
    expect(
      issues({ owner: 'invocation', selectionOwner: 'continuous' }, { kind: 'blank' } as never),
    ).toEqual(['selectionOwner', 'mount']);
  });
});
