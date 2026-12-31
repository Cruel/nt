import { createHash } from 'node:crypto';
import { describe, expect, it } from 'vite-plus/test';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { createDefaultAuthoringRecord } from '../project/entity-operations';
import { defaultTestData } from '../../shared/project-schema/authoring-tests';
import { projectFromNativeCompletePreparation } from '../../main/services/native-authoring-runtime-preparation';
import type { NativeAuthoringPreparation } from '../../main/services/native-authoring-worker-contract';

// Test-only revision oracle. Real XXH3-128 is verified through the native addon tests.
const sourceRevisionFor = (bytes: Uint8Array) =>
  `xxh3-128:${createHash('sha256').update(bytes).digest('hex').slice(0, 32)}`;
const digest = (text: string) => sourceRevisionFor(Buffer.from(text));

function fixture() {
  const project = createAuthoringProject({ id: 'native-working', name: 'Saved Project' });
  project.rooms.start = createDefaultAuthoringRecord(
    'rooms',
    'start',
  ) as typeof project.rooms.start;
  project.entrypoint = { kind: 'room', id: 'start' };
  project.tests.smoke = { id: 'smoke', label: 'Smoke', data: defaultTestData('Smoke') };
  const revision = digest('source');
  const prepared: NativeAuthoringPreparation = {
    accepted: true,
    error: '',
    workingRevision: 3,
    project: {
      project: { ...project.project, name: 'Dirty Project' },
      settings: project.settings,
      export: project.export,
      bootstrapModule: project.bootstrapModule,
      undefinedInteractionProgram: project.undefinedInteractionProgram,
      entrypoint: project.entrypoint,
      inventories: project.inventories,
      interactableInstances: project.interactableInstances,
      localization: project.localization,
    },
    recordOverrides: {
      rooms: { start: { ...project.rooms.start, label: 'Unsaved Room' } },
      tests: {
        smoke: { ...project.tests.smoke, label: 'Unsaved Test' },
      },
    },
    sourceRevisions: { 'project.yaml': revision },
    textOverlays: {},
    shaderOverlays: {},
    diagnostics: [],
  };
  return { project, prepared };
}

describe('native complete Project projection', () => {
  it('treats C++ complete record values as authoritative without TypeScript re-normalization', () => {
    const { project, prepared } = fixture();
    const completeProject = {
      ...project,
      rooms: { ...project.rooms },
      tests: { ...project.tests },
    };
    const projected = projectFromNativeCompletePreparation({ ...prepared, completeProject });
    expect(projected.rooms).toBe(completeProject.rooms);
    expect(projected.tests).toBe(completeProject.tests);
    expect(projected.project).toBe(completeProject.project);
    expect(projected.speech).toEqual({});
    expect(projected).toMatchObject(completeProject);
    expect(() =>
      projectFromNativeCompletePreparation({
        ...prepared,
        completeProject: { ...completeProject, rooms: [] },
      }),
    ).toThrow('malformed rooms transport');
    expect(() =>
      projectFromNativeCompletePreparation({
        ...prepared,
        completeProject: { ...completeProject, schema: 'invalid' },
      }),
    ).toThrow('invalid transport shape');
    expect(() =>
      projectFromNativeCompletePreparation({
        ...prepared,
        completeProject: { ...completeProject, bootstrapModule: null },
      }),
    ).toThrow('invalid transport shape');
  });
});
