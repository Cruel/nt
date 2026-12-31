import type { JsonValue } from './json-value';
import { buildJsonPointer, parseJsonPointer, type JsonPointer } from './json-pointer';
import type {
  SaveUnitCommandAttribution,
  SaveUnitDescriptor,
  SaveUnitId,
  SaveUnitPersistencePolicy,
  SaveUnitResolution,
} from './save-unit-types';
import type { WorkbenchResource, WorkbenchTab } from '@/workbench/workbench-types';

export const PROJECT_SETTINGS_SAVE_UNIT_ID: SaveUnitId = 'project:settings';
export const PROJECT_SETTINGS_OWNED_PATHS: JsonPointer[] = [
  '/project',
  '/settings',
  '/bootstrapModule',
  '/undefinedInteractionProgram',
  '/entrypoint',
  '/prefetchHints',
  '/sessionStages',
  '/profiles',
  '/unlocks',
  '/profileProperties',
  '/inputActions',
  '/export/assetMemoryPolicies',
];

export const EXPORT_PROFILE_OWNED_PATHS: JsonPointer[] = ['/export/runtime', '/export/profiles'];

/** These project-scoped Save units persist automatically, unlike authored
 * records. All callers use the native scoped Save, never a second YAML writer. */
export const CONFIGURATION_AUTOSAVE_SAVE_UNIT_IDS = [
  PROJECT_SETTINGS_SAVE_UNIT_ID,
  'project:platform-export-profiles',
] as const;

export function isConfigurationAutosaveSaveUnit(saveUnitId: SaveUnitId | null): boolean {
  return (
    saveUnitId !== null &&
    (CONFIGURATION_AUTOSAVE_SAVE_UNIT_IDS as readonly string[]).includes(saveUnitId)
  );
}

export const SAVE_UNIT_IDS = {
  assetCollection: 'collection:assets',
  materialCollection: 'collection:materials',
  testCollection: 'collection:tests',
  variableCollection: 'collection:variables',
  traitCollection: 'collection:traits',
  projectSettings: PROJECT_SETTINGS_SAVE_UNIT_ID,
  localization: 'project:localization',
  typography: 'project:typography',
  platformExportProfiles: 'project:platform-export-profiles',
  projectChapters: 'project:chapters',
  projectTags: 'project:tags',
  projectExplorerOptions: 'project:explorer-options',
  assetImportWorkflow: 'workflow:asset-import',
  imageGenerationAssetWorkflow: 'workflow:image-generation-assets',
  shaderCompiledOutputWorkflow: 'workflow:shader-compiled-output',
  playRecorderWorkflow: 'workflow:play-recorder',
  newEntityWorkflow: 'workflow:new-entity',
  discardWorkflow: 'workflow:discard-dirty-units',
} as const satisfies Record<string, SaveUnitId>;

export const MUTATION_SURFACE_ATTRIBUTIONS = {
  explorerStructuralChanges: {
    originSaveUnitId: 'structure:<collection>',
    persistencePolicy: 'auto-commit',
  },
  explorerOptionsAndVisibility: {
    originSaveUnitId: SAVE_UNIT_IDS.projectExplorerOptions,
    persistencePolicy: 'auto-commit',
  },
  assetImport: {
    originSaveUnitId: SAVE_UNIT_IDS.assetImportWorkflow,
    persistencePolicy: 'auto-commit',
  },
  imageGenerationAssets: {
    originSaveUnitId: SAVE_UNIT_IDS.imageGenerationAssetWorkflow,
    persistencePolicy: 'auto-commit',
  },
  exportProfileEditing: {
    originSaveUnitId: SAVE_UNIT_IDS.platformExportProfiles,
    persistencePolicy: 'manual-save',
  },
  shaderCompiledOutputs: {
    originSaveUnitId: SAVE_UNIT_IDS.shaderCompiledOutputWorkflow,
    persistencePolicy: 'manual-save',
  },
  playRecorderTests: {
    originSaveUnitId: SAVE_UNIT_IDS.playRecorderWorkflow,
    persistencePolicy: 'manual-save',
  },
  newEntity: {
    originSaveUnitId: SAVE_UNIT_IDS.newEntityWorkflow,
    persistencePolicy: 'auto-commit',
  },
  discardDirtyUnits: {
    originSaveUnitId: SAVE_UNIT_IDS.discardWorkflow,
    persistencePolicy: 'manual-save',
  },
  layoutSystemRole: {
    originSaveUnitId: SAVE_UNIT_IDS.projectSettings,
    persistencePolicy: 'manual-save',
  },
} as const satisfies Record<
  string,
  { originSaveUnitId: SaveUnitId; persistencePolicy: SaveUnitPersistencePolicy }
>;

const RECORD_EDITOR_COLLECTIONS = {
  'asset-detail': 'assets',
  'animation-detail': 'animations',
  'material-detail': 'materials',
  'layout-detail': 'layouts',
  'archetype-detail': 'archetypes',
  'character-detail': 'characters',
  'room-detail': 'rooms',
  'stage-detail': 'stages',
  'composition-detail': 'compositions',
  'motion-track-detail': 'motion-tracks',
  'interactable-detail': 'interactables',
  'dialogue-detail': 'dialogues',
  'scene-detail': 'scenes',
  'test-detail': 'tests',
  'placeholder-entity': null,
  'verb-detail': 'verbs',
  'interaction-detail': 'interactions',
  'map-detail': 'maps',
  'script-module-detail': 'scripts',
} as const satisfies Record<string, string | readonly string[] | null>;

/** Canonical record owner collections, shared by the field identity resolver.
 * Keep Save-unit ownership in this registry rather than duplicating it in
 * presentation code. */
export const RECORD_SAVE_UNIT_COLLECTIONS: ReadonlySet<string> = new Set(
  Object.values(RECORD_EDITOR_COLLECTIONS).flatMap((value) =>
    value === null ? [] : typeof value === 'string' ? [value] : [...value],
  ),
);

const NON_CONTENT_EDITOR_TYPES = new Set([
  'candidate-repair', // Pre-admission physical source CAS, never a Project Save unit.
  'engine-preview',
  'full-game-preview',
  'image-generation',
  'comfyui-workflows',
  'components',
  'settings',
  'engine-shader-source',
]);

function canonicalPaths(paths: JsonPointer[]): JsonPointer[] {
  return [...new Set(paths.map((path) => buildJsonPointer(parseJsonPointer(path))))].sort((a, b) =>
    a.localeCompare(b),
  );
}

function descriptor(options: {
  id: SaveUnitId;
  kind: SaveUnitDescriptor['kind'];
  ownedPaths?: JsonPointer[];
  persistencePolicy?: SaveUnitPersistencePolicy;
  resource?: WorkbenchResource;
  editorType: string;
  tabId?: string;
}): SaveUnitDescriptor {
  const ownedPaths = canonicalPaths(options.ownedPaths ?? []);
  return {
    id: options.id,
    kind: options.kind,
    ownedPaths,
    dependencies: [],
    associatedTabIds: options.tabId ? [options.tabId] : [],
    associatedResourceIds: options.resource ? [options.resource.stableId] : [],
    associatedEditorTypes: [options.editorType],
    pendingRawInputPaths: ownedPaths,
    atomicTransactionGroupIds: [],
    persistencePolicy: options.persistencePolicy ?? 'manual-save',
  };
}

function unsupported(
  resource: WorkbenchResource | undefined,
  editorType: string,
  reason: string,
): SaveUnitResolution {
  return {
    status: 'unsupported',
    editorType,
    resourceId: resource?.stableId ?? null,
    reason,
  };
}

export function recordSaveUnitId(collection: string, entityId: string): SaveUnitId {
  return `record:${collection}:${entityId}`;
}

export function collectionSaveUnitId(collection: string): SaveUnitId {
  return `collection:${collection}`;
}

export function structuralSaveUnitId(collection: string): SaveUnitId {
  return `structure:${collection}`;
}

/** The timing of one recording. Every Dialogue Line and the Audio Asset Editor share this unit. */
export function speechSaveUnitId(audioAssetId: string): SaveUnitId {
  return `speech:${audioAssetId}`;
}

/** The unit of the last focused view inside the active tab. A view that edits another unit than its
 * tab, such as a waveform, marks its root element with `data-save-unit`. */
export function focusedSaveUnitId(): SaveUnitId | null {
  if (typeof document === 'undefined') return null;
  const owner = document.activeElement?.closest<HTMLElement>('[data-save-unit]');
  return owner?.dataset.saveUnit || null;
}

/** Speech Sidecars that a tab presents besides its own Save unit. */
export function speechSaveUnitsForTab(
  tab: WorkbenchTab,
  projects: readonly (JsonValue | null)[],
): SaveUnitId[] {
  const id = tab.resource?.entityId;
  if (!id || (tab.editorType !== 'asset-detail' && tab.editorType !== 'dialogue-detail')) return [];
  const units = new Set<SaveUnitId>();
  for (const project of projects) {
    const speech = (project as { speech?: Record<string, unknown> } | null)?.speech ?? {};
    for (const [asset, sidecar] of Object.entries(speech)) {
      const tracks = (sidecar as { revealTimingTracks?: unknown } | null)?.revealTimingTracks;
      if (
        tab.editorType === 'asset-detail'
          ? asset === id
          : Array.isArray(tracks) &&
            tracks.some((track: { dialogue?: unknown } | null) => track?.dialogue === id)
      )
        units.add(speechSaveUnitId(asset));
    }
  }
  return [...units].sort();
}

export function sourceSaveUnitId(sourceId: string): SaveUnitId {
  return `source-file:${sourceId}`;
}

export function sourceIdFromSaveUnitId(saveUnitId: SaveUnitId): string | null {
  return saveUnitId.startsWith('source-file:') ? saveUnitId.slice('source-file:'.length) : null;
}

export function manualSaveAttribution(originSaveUnitId: SaveUnitId): SaveUnitCommandAttribution {
  return { originSaveUnitId, persistencePolicy: 'manual-save' };
}

export function autoCommitAttribution(originSaveUnitId: SaveUnitId): SaveUnitCommandAttribution {
  return { originSaveUnitId, persistencePolicy: 'auto-commit' };
}

export function resolveSaveUnitForResource(
  resource: WorkbenchResource | undefined,
  editorType: string,
  document: JsonValue | null,
  tabId?: string,
): SaveUnitResolution {
  void document;

  if (Object.prototype.hasOwnProperty.call(RECORD_EDITOR_COLLECTIONS, editorType)) {
    if (!resource?.collection || !resource.entityId) {
      return unsupported(
        resource,
        editorType,
        'Record editor is missing its collection or entity ID.',
      );
    }
    const expectedCollection =
      RECORD_EDITOR_COLLECTIONS[editorType as keyof typeof RECORD_EDITOR_COLLECTIONS];
    const expectedCollections: readonly string[] | null =
      expectedCollection === null
        ? null
        : typeof expectedCollection === 'string'
          ? [expectedCollection]
          : expectedCollection;
    const supportsCollection =
      expectedCollections === null || expectedCollections.includes(resource.collection);
    if (!supportsCollection) {
      const expected = expectedCollections?.join("' or '") ?? '';
      return unsupported(
        resource,
        editorType,
        `Record editor '${editorType}' requires collection '${expected}', not '${resource.collection}'.`,
      );
    }
    return {
      status: 'savable',
      descriptor: descriptor({
        id: recordSaveUnitId(resource.collection, resource.entityId),
        kind: 'record',
        ownedPaths: [
          buildJsonPointer([resource.collection, resource.entityId]),
          buildJsonPointer(['editor', 'recordMetadata', resource.collection, resource.entityId]),
        ],
        resource,
        editorType,
        tabId,
      }),
    };
  }

  if (editorType === 'source-file') {
    if (!resource?.sourceId) {
      return unsupported(resource, editorType, 'Source editor is missing its source-file ID.');
    }
    return {
      status: 'savable',
      descriptor: descriptor({
        id: sourceSaveUnitId(resource.sourceId),
        kind: 'source-file',
        resource,
        editorType,
        tabId,
      }),
    };
  }

  const collectionEditor =
    editorType === 'asset-library'
      ? { id: SAVE_UNIT_IDS.assetCollection, path: '/assets', collection: 'assets' }
      : editorType === 'material-library'
        ? { id: SAVE_UNIT_IDS.materialCollection, path: '/materials', collection: 'materials' }
        : editorType === 'test-suite'
          ? { id: SAVE_UNIT_IDS.testCollection, path: '/tests', collection: 'tests' }
          : editorType === 'variables'
            ? { id: SAVE_UNIT_IDS.variableCollection, path: '/variables', collection: 'variables' }
            : editorType === 'traits'
              ? { id: SAVE_UNIT_IDS.traitCollection, path: '/traits', collection: 'traits' }
              : null;
  if (collectionEditor) {
    return {
      status: 'savable',
      descriptor: descriptor({
        id: collectionEditor.id,
        kind: 'collection',
        ownedPaths: [
          collectionEditor.path,
          buildJsonPointer(['editor', 'recordMetadata', collectionEditor.collection]),
        ],
        resource,
        editorType,
        tabId,
      }),
    };
  }

  const projectEditor =
    editorType === 'project-settings'
      ? {
          id: SAVE_UNIT_IDS.projectSettings,
          kind: 'project-settings' as const,
          paths: PROJECT_SETTINGS_OWNED_PATHS,
        }
      : editorType === 'typography'
        ? {
            id: SAVE_UNIT_IDS.typography,
            kind: 'project-tool' as const,
            paths: ['/typography'],
          }
        : editorType === 'localization'
          ? {
              id: SAVE_UNIT_IDS.localization,
              kind: 'project-tool' as const,
              paths: ['/localization'],
            }
          : editorType === 'platform-export' || editorType === 'platform-export-profiles'
            ? {
                id: SAVE_UNIT_IDS.platformExportProfiles,
                kind: 'project-tool' as const,
                paths: EXPORT_PROFILE_OWNED_PATHS,
              }
            : editorType === 'project-chapters'
              ? {
                  id: SAVE_UNIT_IDS.projectChapters,
                  kind: 'project-tool' as const,
                  paths: ['/editor/chapters'],
                }
              : editorType === 'project-tags'
                ? {
                    id: SAVE_UNIT_IDS.projectTags,
                    kind: 'project-tool' as const,
                    paths: ['/editor/tags'],
                  }
                : null;
  if (projectEditor) {
    return {
      status: 'savable',
      descriptor: descriptor({
        id: projectEditor.id,
        kind: projectEditor.kind,
        ownedPaths: projectEditor.paths,
        resource,
        editorType,
        tabId,
      }),
    };
  }

  if (NON_CONTENT_EDITOR_TYPES.has(editorType)) {
    return {
      status: 'non-content',
      descriptor: descriptor({
        id: `tool:${editorType}`,
        kind: 'non-content-tool',
        persistencePolicy: 'auto-commit',
        resource,
        editorType,
        tabId,
      }),
    };
  }

  return unsupported(resource, editorType, `Editor type '${editorType}' has no save-unit mapping.`);
}

export function resolveSaveUnitForTab(
  tab: WorkbenchTab,
  document: JsonValue | null,
): SaveUnitResolution {
  return resolveSaveUnitForResource(tab.resource, tab.editorType, document, tab.id);
}
