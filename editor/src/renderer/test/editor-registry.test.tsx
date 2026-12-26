import { describe, expect, it } from 'vite-plus/test';
import {
  buildAssetsEditorTab,
  buildDefaultRecordTab,
  buildMaterialsEditorTab,
  buildTestsEditorTab,
  buildVariablesEditorTab,
  resolveEditorPolicies,
} from '@/workbench/editor-registry';
import { defaultEditorRegistry } from '@/workbench/default-editors';
import { resolveSaveUnitForTab } from '@/project/save-unit-registry';
import type { AssetNode } from '@/stores/workspace-store';

describe('editor registry', () => {
  it('resolves default preview editor policies', () => {
    const enginePreviewRegistration = defaultEditorRegistry.resolve('engine-preview');
    const playRegistration = defaultEditorRegistry.resolve('full-game-preview');

    expect(enginePreviewRegistration).not.toBeNull();
    expect(playRegistration).not.toBeNull();
    expect(resolveEditorPolicies(enginePreviewRegistration!)).toEqual({
      mountPolicy: 'active-only',
      previewHostPolicy: 'none',
      previewPersistence: undefined,
    });
    expect(resolveEditorPolicies(playRegistration!)).toEqual({
      mountPolicy: 'keep-mounted-while-open',
      previewHostPolicy: 'dedicated-while-open',
      previewPersistence: 'stateful',
    });
  });

  it('keeps lightweight Material previews out of the engine host pool', () => {
    const registration = defaultEditorRegistry.resolve('material-detail');
    expect(registration).not.toBeNull();
    expect(resolveEditorPolicies(registration!)).toEqual({
      mountPolicy: 'active-only',
      previewHostPolicy: 'none',
      previewPersistence: undefined,
    });
  });

  it('marks derived embedded engine preview editors as dedicated while keeping editors active-only', () => {
    const pooledDerivedEditorTypes = [
      'layout-detail',
      'character-detail',
      'room-detail',
      'dialogue-detail',
      'scene-detail',
    ];

    for (const editorType of pooledDerivedEditorTypes) {
      const registration = defaultEditorRegistry.resolve(editorType);
      expect(registration).not.toBeNull();
      expect(resolveEditorPolicies(registration!)).toEqual({
        mountPolicy: 'active-only',
        previewHostPolicy: 'dedicated-while-open',
        previewPersistence: 'derived',
      });
    }
  });

  it('routes Stage records to a dedicated Stage editor and record Save Unit', () => {
    const tab = buildDefaultRecordTab({
      id: 'stage-hall',
      label: 'Hall',
      type: 'stage',
      collection: 'stages',
      entityId: 'hall',
    } as AssetNode);
    expect(tab).toMatchObject({
      editorType: 'stage-detail',
      resource: { stableId: 'record:stages:hall', collection: 'stages', entityId: 'hall' },
    });
    expect(defaultEditorRegistry.resolve(tab!.editorType)?.component).toBeDefined();
    expect(resolveSaveUnitForTab(tab!, {})).toMatchObject({
      status: 'savable',
      descriptor: {
        id: 'record:stages:hall',
        ownedPaths: ['/editor/recordMetadata/stages/hall', '/stages/hall'],
      },
    });
  });

  it('builds collective tabs as project-scoped tabs', () => {
    expect(buildAssetsEditorTab()).toMatchObject({
      editorType: 'asset-library',
      resource: { kind: 'project', stableId: 'assets' },
    });
    expect(buildAssetsEditorTab('logo')).toMatchObject({
      editorType: 'asset-library',
      resource: { kind: 'project', stableId: 'assets', entityId: 'logo' },
    });
    expect(buildMaterialsEditorTab()).toMatchObject({
      editorType: 'material-library',
      resource: { kind: 'project', stableId: 'materials', collection: 'materials' },
    });
    expect(
      buildDefaultRecordTab({
        id: 'materials',
        label: 'Materials',
        type: 'folder',
        collection: 'materials',
      } as AssetNode),
    ).toMatchObject({ editorType: 'material-library' });

    expect(buildTestsEditorTab()).toMatchObject({
      editorType: 'test-suite',
      resource: { kind: 'project', stableId: 'tests' },
    });
    expect(buildTestsEditorTab('smoke')).toMatchObject({
      editorType: 'test-suite',
      resource: { kind: 'project', stableId: 'tests', entityId: 'smoke' },
    });
    expect(buildVariablesEditorTab()).toMatchObject({
      editorType: 'variables',
      resource: { kind: 'project', stableId: 'variables' },
    });
    expect(buildVariablesEditorTab('score')).toMatchObject({
      editorType: 'variables',
      resource: { kind: 'project', stableId: 'variables', entityId: 'score' },
    });
  });
});
