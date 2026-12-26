import { beforeEach, describe, expect, it } from 'vite-plus/test';
import { useCommandStore } from '@/commands/command-store';
import { useProjectStore } from '@/project/project-store';
import {
  classifyAssetReverseDependencies,
  classifyAuthoringGraphMutation,
} from '../../shared/authoring-graph-input-classifier';
import {
  createAuthoringProject,
  isAuthoringProject,
} from '../../shared/project-schema/authoring-project';
import { defaultMaterialData } from '../../shared/project-schema/authoring-materials';
import { defaultRoomData } from '../../shared/project-schema/authoring-rooms';
import { admitNativeRendererCommandFixture } from '../test-support/native-acknowledged-command-fixture';

describe('authoritative project publication', () => {
  beforeEach(() => {
    useProjectStore.getState().clearProject();
    useCommandStore.getState().resetCommandHistory();
  });

  it('rejects a non-object projection atomically; semantic admission belongs to native', () => {
    expect(
      useProjectStore.getState().loadProjectDocument({
        document: [],
        projectPath: '/mock',
        projectFilePath: '/mock/game.json',
      }),
    ).toBe(false);
    expect(useProjectStore.getState()).toMatchObject({
      document: null,
      savedDocument: null,
      projectRevision: 0,
      projectInstanceId: null,
      lastMutationPublication: null,
      historyCursor: -1,
    });
  });

  it('publishes immutable native-acknowledged old/new documents and monotonic revisions', async () => {
    const project = createAuthoringProject();
    project.rooms.foyer = { id: 'foyer', label: 'Foyer', data: defaultRoomData('Foyer') };
    project.rooms.hall = { id: 'hall', label: 'Hall', data: defaultRoomData('Hall') };
    admitNativeRendererCommandFixture(project);
    const load = useProjectStore.getState();
    expect(load.projectRevision).toBe(1);
    expect(load.lastMutationPublication?.changeSet.kind).toBe('load');
    const firstProject = load.admittedProject;

    const result = await useCommandStore.getState().executeCommandAsync({
      type: 'project.replaceAtPath',
      payload: { path: '/rooms/foyer/label', value: 'Hall' },
      originSaveUnitId: 'record:rooms:foyer',
      persistencePolicy: 'manual-save',
    });
    expect(result.ok).toBe(true);
    const changed = useProjectStore.getState();
    expect(changed.projectRevision).toBe(2);
    expect(changed.lastMutationPublication).toMatchObject({
      previousProject: firstProject,
      changeSet: {
        kind: 'command',
        projectRevision: 2,
        affectedPaths: ['/rooms/foyer/label'],
      },
    });
    expect(Object.isFrozen(changed.document)).toBe(true);
    expect(changed.admittedProject?.rooms.hall).toBe(firstProject?.rooms.hall);
    expect(changed.admittedProject?.rooms.foyer.data).toBe(firstProject?.rooms.foyer.data);
    expect(changed.admittedProject?.assets).toBe(firstProject?.assets);
    expect(changed.admittedProject?.editor).toBe(firstProject?.editor);
    expect((changed.document as typeof project).rooms).toBe(changed.admittedProject?.rooms);

    changed.markSaved({ projectPath: '/new', projectFilePath: '/new/game.json' });
    expect(useProjectStore.getState().projectRevision).toBe(2);
    expect(useProjectStore.getState().lastMutationPublication).toBe(
      changed.lastMutationPublication,
    );
  });

  it('publishes an external create/delete candidate as one normal replace revision', () => {
    expect(
      useProjectStore.getState().loadProjectDocument({
        document: { rooms: { foyer: { label: 'Foyer' } } },
        savedDocument: { rooms: { foyer: { label: 'Foyer' } } },
        projectPath: '/mock',
        projectFilePath: '/mock/project.yaml',
      }),
    ).toBe(true);
    const before = useProjectStore.getState();

    expect(
      before.publishExternalReconciliation({
        document: { rooms: { hall: { label: 'Hall' } } },
        savedDocument: { rooms: { hall: { label: 'Hall' } } },
        scriptSourcePaths: {},
        affectedPaths: ['/rooms/foyer', '/rooms/hall'],
      }),
    ).toBe(true);

    const published = useProjectStore.getState();
    expect(published.projectRevision).toBe(before.projectRevision + 1);
    expect(published.document).toEqual({ rooms: { hall: { label: 'Hall' } } });
    expect(published.savedDocument).toEqual({ rooms: { hall: { label: 'Hall' } } });
    expect(published.lastMutationPublication).toMatchObject({
      previousProject: before.admittedProject,
      changeSet: {
        kind: 'external',
        affectedPaths: ['/rooms/foyer', '/rooms/hall'],
      },
    });
  });

  it('merges an auto-committed Material shader copy without discarding unrelated dirty Material edits', async () => {
    const project = createAuthoringProject();
    project.materials.base = {
      id: 'base',
      label: 'Base',
      data: defaultMaterialData('Base', 'postprocess-tint'),
    };
    project.materials.panel = {
      id: 'panel',
      label: 'Panel',
      data: defaultMaterialData('Panel', 'engine-2d'),
    };
    admitNativeRendererCommandFixture(project);
    const base = {
      kind: 'material' as const,
      material: { $ref: { collection: 'materials' as const, id: 'base' } },
    };
    const edited = {
      ...defaultMaterialData('Panel', 'postprocess-tint'),
      base,
      parameters: { u_tint: { value: [0.2, 0.3, 0.4, 1] as [number, number, number, number] } },
    };
    expect(
      (
        await useCommandStore.getState().executeCommandAsync({
          type: 'material.replaceData',
          payload: { materialId: 'panel', data: edited },
          originSaveUnitId: 'record:materials:panel',
          persistencePolicy: 'manual-save',
        })
      ).ok,
    ).toBe(true);

    expect(
      useProjectStore
        .getState()
        .applyCommittedMaterialShaderCopy('panel', 'fragment', 'shaders/materials/panel/fs.sc'),
    ).toBe(true);

    const state = useProjectStore.getState();
    expect(isAuthoringProject(state.document)).toBe(true);
    expect(isAuthoringProject(state.savedDocument)).toBe(true);
    if (!isAuthoringProject(state.document) || !isAuthoringProject(state.savedDocument))
      throw new Error('Expected valid Project state.');
    expect(state.document.materials.panel.data).toMatchObject({
      base,
      parameters: { u_tint: { value: [0.2, 0.3, 0.4, 1] } },
      shader: { fragment: { kind: 'project', path: 'shaders/materials/panel/fs.sc' } },
    });
    expect(state.savedDocument.materials.panel.data).toMatchObject({
      base: { kind: 'preset', preset: 'engine-2d' },
      parameters: {},
      shader: { fragment: { kind: 'project', path: 'shaders/materials/panel/fs.sc' } },
    });
  });

  it('publishes each native-acknowledged command with exact affected paths', async () => {
    const project = createAuthoringProject();
    project.rooms.foyer = { id: 'foyer', label: 'Foyer', data: defaultRoomData('Foyer') };
    admitNativeRendererCommandFixture(project);

    expect(
      (
        await useCommandStore.getState().executeCommandAsync({
          type: 'project.replaceAtPath',
          payload: { path: '/rooms/foyer/label', value: 'Hall' },
          originSaveUnitId: 'record:rooms:foyer',
          persistencePolicy: 'manual-save',
        })
      ).ok,
    ).toBe(true);
    expect(useProjectStore.getState().lastMutationPublication?.changeSet).toMatchObject({
      kind: 'command',
      projectRevision: 2,
      affectedPaths: ['/rooms/foyer/label'],
    });

    expect(
      (
        await useCommandStore.getState().executeCommandAsync({
          type: 'project.replaceAtPath',
          payload: { path: '/rooms/foyer/data/displayName', value: 'After' },
          originSaveUnitId: 'record:rooms:foyer',
          persistencePolicy: 'manual-save',
        })
      ).ok,
    ).toBe(true);
    const beforeCommit = useProjectStore.getState().lastMutationPublication;
    expect(beforeCommit?.changeSet).toMatchObject({
      kind: 'command',
      projectRevision: 3,
      affectedPaths: ['/rooms/foyer/data/displayName'],
    });

    expect(useProjectStore.getState().projectRevision).toBe(3);
    expect(useProjectStore.getState().lastMutationPublication).toBe(beforeCommit);
  });

  it('classifies exact field and reverse source-resolution impacts without graph diffing', () => {
    const indexes = {
      contributionKeysByOwnerPath: new Map([['/layouts/main', ['record:layouts:main']]]),
      contributionKeysByDerivationKey: new Map([
        [JSON.stringify(['source-resolution-asset', 'layout-script']), ['record:layouts:main']],
        [JSON.stringify(['source-asset', 'layout-script']), ['record:layouts:main']],
      ]),
    };
    expect(classifyAuthoringGraphMutation(['/layouts/main/description'], indexes)).toEqual({
      kind: 'graph-stable',
    });
    expect(classifyAuthoringGraphMutation(['/layouts/main/data/rml/sourceText'], indexes)).toEqual({
      kind: 'incremental',
      contributionKeys: ['record:layouts:main'],
      sourceAnalysisOwnerKeys: ['record:layouts:main'],
      symbolProjectionOwnerKeys: [],
    });
    expect(classifyAuthoringGraphMutation(['/layouts/main/data/lua/sourceText'], indexes)).toEqual({
      kind: 'incremental',
      contributionKeys: ['record:layouts:main'],
      sourceAnalysisOwnerKeys: ['record:layouts:main'],
      symbolProjectionOwnerKeys: [],
    });
    expect(classifyAuthoringGraphMutation(['/layouts/main/data/rcss/sourceText'], indexes)).toEqual(
      { kind: 'graph-stable' },
    );
    expect(classifyAssetReverseDependencies('layout-script', 'path', indexes)).toEqual([
      'record:layouts:main',
    ]);
    expect(classifyAssetReverseDependencies('layout-script', 'contentHash', indexes)).toEqual([
      'record:layouts:main',
    ]);
    expect(classifyAssetReverseDependencies('layout-script', 'extension', indexes)).toEqual([
      'record:layouts:main',
    ]);
  });

  it('executes value-dependent classifiers from old and new admitted values', () => {
    const messageId = '11111111-1111-4111-8111-111111111111';
    const indexes = {
      contributionKeysByOwnerPath: new Map([['/rooms/foyer', ['record:rooms:foyer']]]),
      contributionKeysByDerivationKey: new Map([
        [JSON.stringify(['localization-lookup', 'room.foyer']), ['record:rooms:foyer']],
        [JSON.stringify(['project-field', '/localization/defaultLocale']), ['record:rooms:foyer']],
      ]),
    };
    const previousProject = {
      rooms: { foyer: { localProperties: [{ id: 'mood', value: 'calm' }] } },
      assets: { background: { data: { contentHash: `sha256:${'0'.repeat(64)}` } } },
      localization: {
        sourceLocale: 'en',
        defaultLocale: 'en',
        locales: {
          en: { supported: true, parentLocale: null },
          fr: { supported: true, parentLocale: null },
        },
        messages: { [messageId]: { kind: 'named', key: 'room.foyer', source: 'Foyer' } },
        translations: { fr: { [messageId]: 'Entry hall' } },
      },
    };
    const project = {
      rooms: {
        foyer: {
          localProperties: [
            { id: 'mood', value: 'tense' },
            { id: 'pose', value: 'standing' },
          ],
        },
      },
      assets: { background: { data: { contentHash: `sha256:${'1'.repeat(64)}` } } },
      localization: {
        sourceLocale: 'en',
        defaultLocale: 'fr',
        locales: {
          en: { supported: true, parentLocale: null },
          fr: { supported: true, parentLocale: null },
        },
        messages: { [messageId]: { kind: 'named', key: 'room.foyer', source: 'Foyer' } },
        translations: { fr: { [messageId]: 'Vestibule' } },
      },
    };
    expect(
      classifyAuthoringGraphMutation(['/rooms/foyer/localProperties/0/value'], indexes, {
        previousProject,
        project,
      }),
    ).toEqual({
      kind: 'incremental',
      contributionKeys: ['record:rooms:foyer'],
      sourceAnalysisOwnerKeys: [],
      symbolProjectionOwnerKeys: [],
    });
    expect(
      classifyAuthoringGraphMutation(['/rooms/foyer/localProperties/1'], indexes, {
        previousProject,
        project,
      }),
    ).toEqual({
      kind: 'incremental',
      contributionKeys: ['record:rooms:foyer'],
      sourceAnalysisOwnerKeys: [],
      symbolProjectionOwnerKeys: [],
    });
    expect(
      classifyAuthoringGraphMutation([`/localization/translations/fr/${messageId}`], indexes, {
        previousProject,
        project,
      }),
    ).toEqual({ kind: 'graph-stable' });
    expect(
      classifyAuthoringGraphMutation(['/localization/defaultLocale'], indexes, {
        previousProject,
        project,
      }),
    ).toEqual({
      kind: 'incremental',
      contributionKeys: ['record:rooms:foyer'],
      sourceAnalysisOwnerKeys: [],
      symbolProjectionOwnerKeys: [],
    });
    expect(
      classifyAuthoringGraphMutation(['/assets/background/data/contentHash'], indexes, {
        previousProject,
        project,
      }),
    ).toEqual({ kind: 'graph-stable' });
  });
});
