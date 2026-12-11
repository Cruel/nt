import { describe, expect, it } from 'vite-plus/test';
import { selectProjectDirty, useProjectStore } from '@/project/project-store';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { toJsonValue } from '@/project/json-value';
import { applyJsonPatch } from '@/project/json-patch';

describe('project store selectors', () => {
  it('shares immutable working content and does not publish local-only metadata as a content revision', () => {
    useProjectStore.getState().loadProjectDocument({
      document: {
        rooms: { a: { label: 'A' }, b: { label: 'B' } },
        editor: { tags: [], workbench: null },
      },
      projectPath: '/mock',
      projectFilePath: '/mock/project.yaml',
      nativeSession: true,
      nativeDirtyOwnerPaths: {},
    });
    const before = useProjectStore.getState();
    const local = applyJsonPatch(before.document!, [
      { op: 'replace', path: '/editor/workbench', value: { active: 'a' } },
    ]);
    expect(
      before.replaceDocumentFromCommand(local.document, 0, {
        kind: 'command',
        affectedPaths: local.touchedPaths,
      }),
    ).toBe(true);
    const afterLocal = useProjectStore.getState();
    expect(afterLocal.admittedProject).toBe(before.admittedProject);
    expect(afterLocal.projectRevision).toBe(before.projectRevision);
    expect(selectProjectDirty(afterLocal)).toBe(false);
    const tracked = applyJsonPatch(afterLocal.document!, [
      { op: 'replace', path: '/editor/tags', value: ['new'] },
    ]);
    expect(
      afterLocal.replaceDocumentFromCommand(tracked.document, 1, {
        kind: 'command',
        affectedPaths: tracked.touchedPaths,
      }),
    ).toBe(true);
    const afterTracked = useProjectStore.getState();
    expect(afterTracked.projectRevision).toBe(before.projectRevision + 1);
    expect(afterTracked.admittedProject?.rooms).toBe(before.admittedProject?.rooms);
    afterTracked.clearProject();
  });
  it('stores and clears the opaque active Project session id', () => {
    useProjectStore.getState().loadProjectDocument({
      document: createAuthoringProject(),
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/project.yaml',
      projectSessionId: 'opaque-session',
    });

    expect(useProjectStore.getState().projectSessionId).toBe('opaque-session');
    useProjectStore.getState().clearProject();
    expect(useProjectStore.getState().projectSessionId).toBeNull();
  });

  it('derives dirty state from the saved document baseline', () => {
    expect(selectProjectDirty({ document: { room: {} }, savedDocument: { room: {} } })).toBe(false);
    expect(
      selectProjectDirty({
        document: { room: { foyer: {} } },
        savedDocument: { room: {} },
      }),
    ).toBe(true);
    expect(selectProjectDirty({ document: null, savedDocument: { room: {} } })).toBe(false);
    expect(selectProjectDirty({ document: { room: {} }, savedDocument: null })).toBe(true);
  });

  it('tracks a saved document snapshot separately from the current document', () => {
    const store = useProjectStore.getState();
    store.loadProjectDocument({
      document: { room: { foyer: ['foyer', 'old'] } },
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/game.json',
    });
    expect(useProjectStore.getState().savedDocument).toEqual({ room: { foyer: ['foyer', 'old'] } });

    useProjectStore.getState().replaceDocumentFromCommand({ room: { foyer: ['foyer', 'new'] } }, 0);
    expect(useProjectStore.getState().document).toEqual({ room: { foyer: ['foyer', 'new'] } });
    expect(useProjectStore.getState().savedDocument).toEqual({ room: { foyer: ['foyer', 'old'] } });

    useProjectStore.getState().markSaved();
    expect(useProjectStore.getState().savedDocument).toEqual({ room: { foyer: ['foyer', 'new'] } });
  });

  it('does not replace the live document with save-only metadata snapshots', () => {
    const store = useProjectStore.getState();
    store.loadProjectDocument({
      document: {
        editor: { workbench: null },
        rooms: { foyer: { label: 'Foyer' } },
      },
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/game.json',
    });

    store.markSaved({
      document: {
        editor: { workbench: { tabsById: { stale: {} } } },
        rooms: { foyer: { label: 'Foyer' } },
      },
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/game.json',
    });

    expect(useProjectStore.getState().document).toEqual({
      editor: { workbench: null },
      rooms: { foyer: { label: 'Foyer' } },
    });
    expect(useProjectStore.getState().savedDocument).toEqual({
      editor: { workbench: { tabsById: { stale: {} } } },
      rooms: { foyer: { label: 'Foyer' } },
    });
  });

  it('does not advance the saved content baseline for metadata-only markSaved updates', () => {
    const savedDocument = { rooms: { foyer: { label: 'Foyer' } } };
    const document = { rooms: { foyer: { label: 'Dirty Foyer' } } };
    useProjectStore.setState({
      document,
      savedDocument,
      scriptSourcePaths: {},
    });

    useProjectStore.getState().markSaved({});

    expect(useProjectStore.getState().document).toEqual(document);
    expect(useProjectStore.getState().savedDocument).toEqual(savedDocument);
    expect(selectProjectDirty(useProjectStore.getState())).toBe(true);
  });

  it('persists local editor metadata without advancing tracked editor.yaml content', () => {
    const saved = createAuthoringProject();
    saved.editor.recordMetadata.rooms = {
      hall: { tags: [], color: null },
    };
    const working = structuredClone(saved);
    working.editor.recordMetadata.rooms!.hall!.tags = ['dirty'];
    working.editor.bottomPanel = {
      ...working.editor.bottomPanel,
      visible: false,
    };
    useProjectStore.getState().loadProjectDocument({
      document: saved,
      savedDocument: saved,
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/project.yaml',
    });
    useProjectStore.getState().replaceDocumentFromCommand(toJsonValue(working), 0);

    useProjectStore.getState().markEditorMetadataPersisted(working.editor);

    const state = useProjectStore.getState();
    const persistedWorking = state.document;
    const persistedSaved = state.savedDocument;
    useProjectStore.getState().markEditorMetadataPersisted(working.editor);
    expect(useProjectStore.getState().document).toBe(persistedWorking);
    expect(useProjectStore.getState().savedDocument).toBe(persistedSaved);
    expect((state.document as typeof working).editor.recordMetadata.rooms?.hall?.tags).toEqual([
      'dirty',
    ]);
    expect((state.savedDocument as typeof saved).editor.recordMetadata.rooms?.hall?.tags).toEqual(
      [],
    );
    expect((state.document as typeof working).editor.bottomPanel.visible).toBe(false);
    expect((state.savedDocument as typeof saved).editor.bottomPanel.visible).toBe(false);
    expect(selectProjectDirty(state)).toBe(true);
  });

  it('refreshes main-owned source mappings without changing the working or saved document', () => {
    const document = { rooms: { foyer: { label: 'Dirty foyer' } } };
    const savedDocument = { rooms: { foyer: { label: 'Foyer' } } };
    useProjectStore.setState({
      document,
      savedDocument,
      scriptSourcePaths: {},
    });

    useProjectStore.setState({ scriptSourcePaths: { startup: 'scripts/startup.lua' } });

    expect(useProjectStore.getState().document).toEqual(document);
    expect(useProjectStore.getState().savedDocument).toEqual(savedDocument);
    expect(selectProjectDirty(useProjectStore.getState())).toBe(true);
    expect(useProjectStore.getState().scriptSourcePaths).toEqual({
      startup: 'scripts/startup.lua',
    });
  });

  it('uses no saved baseline for unsaved new projects', () => {
    useProjectStore.getState().loadUnsavedProjectDocument({ room: { foyer: ['foyer'] } });
    expect(useProjectStore.getState().savedDocument).toBeNull();
    expect(selectProjectDirty(useProjectStore.getState())).toBe(true);
  });
});
