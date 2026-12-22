import { useVideoPreparation } from '@/video/useVideoPreparation';
import { createAnimationFromVideoAsset } from '@/editors/stages/video-animation-promotion';
import { useCommandStore } from '@/commands/command-store';
import { useVirtualizer } from '@tanstack/react-virtual';
import { projectEdits } from '@/commands/project-editing';
import type { CommandRequest } from '@/commands/command-types';
import { TagBadge } from '@/components/tags/TagBadge';
import { TagInput } from '@/components/tags/TagInput';
import { Badge } from '@/components/ui/badge';
import { Button } from '@/components/ui/button';
import { Dialog, DialogDescription, DialogPopup, DialogTitle } from '@/components/ui/dialog';
import {
  DropdownMenuCheckboxItem,
  Menu,
  MenuItem,
  MenuPopup,
  MenuSeparator,
  MenuTrigger,
} from '@/components/ui/dropdown-menu';
import { Input } from '@/components/ui/input';
import { Label } from '@/components/ui/label';
import { SearchInput } from '@/components/ui/search-input';
import { Select, SelectItem } from '@/components/ui/select';
import {
  diagnosticCountsForCollection,
  diagnosticSeverityForRecord,
} from '@/diagnostics/project-diagnostic-severity';
import {
  currentAuthoringDeletionGraphSnapshot,
  refreshAuthoringDependencyGraphProjectSources,
  useAuthoringDependencyGraphError,
  useCurrentAuthoringDependencyGraphSnapshot,
  useDisplayedAuthoringDependencyGraphSnapshot,
  useScopedAuthoringDeletionGraphSnapshot,
} from '@/project/authoring-dependency-graph-runtime';
import { semanticUsagesForTarget } from '@/project/authoring-graph-consumers';
import {
  authoringRepairEdgesForTarget,
  generateAuthoringRepairPlan,
  recordTarget,
} from '@/project/authoring-repair';
import { referenceTargetFromEntity } from '@/project/entity-operations';
import { nativeGraphUsages } from '../../main/services/native-semantic-graph-queries';
import type { NativeRendererGraphSnapshot } from '@/project/native-authoring-graph-projection';
import { useEntityUsagesStore } from '@/project/entity-usages-store';
import { buildJsonPointer, hasJsonAtPointer } from '@/project/json-pointer';
import { buildNativeProjectSearchIndex } from '@/project/native-project-search';
import { findProjectSourceByAssetId, useProjectSourceStore } from '@/project/project-source-store';
import { useProjectStore } from '@/project/project-store';
import { CANVAS_DROP_MIME, isCanvasDropRecord } from '../../shared/preview-protocol';
import {
  MUTATION_SURFACE_ATTRIBUTIONS,
  recordSaveUnitId,
  structuralSaveUnitId,
} from '@/project/save-unit-registry';
import { useWorkspaceStore } from '@/stores/workspace-store';
import { NewEntityWizardDialog } from '@/wizard/new-entity/NewEntityWizardDialog';
import { useBottomPanelStore } from '@/workbench/bottom-panel-store';
import { useDraftDirtyStore, type DraftDirtyEntry } from '@/workbench/draft-dirty-store';
import {
  buildAssetsEditorTab,
  buildDefaultRecordTab,
  buildImageGenerationTab,
  buildLocalizationTab,
  buildTypographyTab,
  buildProjectChaptersTab,
  buildProjectSettingsTab,
  buildProjectSourceTab,
  buildProjectTagsTab,
  buildTestsEditorTab,
  buildVariablesEditorTab,
} from '@/workbench/editor-registry';
import { editorProjectStateFromProject } from '@/workbench/project-editor-state';
import { resolveMaterialData } from '../../shared/project-schema/authoring-materials';
import { useWorkbenchStore } from '@/workbench/workbench-store';
import type { WorkbenchTab } from '@/workbench/workbench-types';
import {
  ChevronDown,
  ChevronRight,
  Copy,
  File,
  FileCode,
  FilePlus2,
  FolderOpen,
  Languages,
  MoreHorizontal,
  Palette,
  Search,
  Settings,
  Tags,
  Trash2,
  WholeWord,
  Film,
} from 'lucide-react';
import { memo, useCallback, useEffect, useMemo, useRef, useState } from 'react';
import { useTranslation } from 'react-i18next';
import { parseAssetData } from '../../shared/project-schema/authoring-assets';
import {
  authoringCollectionMetadata,
  type AuthoringCollectionKey,
} from '../../shared/project-schema/authoring-collections';
import {
  type AuthoringProject,
  type AuthoringRecordBase,
} from '../../shared/project-schema/authoring-project';
import { isAuthoringProjectView } from '../../shared/project-schema/authoring-project-view';
import {
  collectProjectTags,
  normalizeTagKey,
  recordEditorMetadata,
} from '../../shared/project-schema/authoring-tags';
import { searchProjectIndex } from '../../shared/project-search/project-search';
import type { ProjectSourceUsage } from '../../shared/project-source-files';
import { chapterVisual, hiddenVisual, visualForCollection } from './collection-visuals';
import { recordTargetKey, useProjectExplorerStore } from './project-explorer-store';
import { visibleExplorerRows } from './project-explorer-visible-rows';
import {
  buildProjectExplorerTree,
  collectiveCollectionSet,
  findProjectExplorerPlacementForTab,
  type ProjectExplorerNode,
} from './project-explorer-tree';
import {
  buildProjectFilesTree,
  filterProjectFiles,
  projectFilesPlacementForSource,
  type ProjectFilesNode,
} from './project-files-tree';
import {
  dispatchWorkspaceToolbarCommand,
  WORKSPACE_TOOLBAR_COMMAND_EVENT,
  type WorkspaceToolbarCommandDetail,
} from './workspace-toolbar-events';
import { RecentProjectsList } from './WorkspaceDashboard';

type EntityAction = 'rename' | 'duplicate' | 'delete' | 'metadata';

interface EntityDialogState {
  action: EntityAction;
  collection: AuthoringCollectionKey;
  entityId?: string;
}

interface NewEntityWizardState {
  collection?: AuthoringCollectionKey;
}

interface ExplorerAlert {
  title: string;
  message: string;
}

interface ContextMenuState {
  node: ProjectExplorerNode;
  x: number;
  y: number;
}

interface HoverDetailsState {
  node: ProjectExplorerNode;
  x: number;
  y: number;
}

interface SourceContextMenuState {
  node: ProjectFilesNode;
  x: number;
  y: number;
}

type SourceOperationAction = 'create-file' | 'create-folder' | 'rename' | 'move' | 'delete';

interface SourceOperationDialogState {
  action: SourceOperationAction;
  node: ProjectFilesNode;
  fileKind?: 'lua' | 'shader';
}

function recordForNode(
  project: AuthoringProject | null,
  node: ProjectExplorerNode,
): AuthoringRecordBase | null {
  if (!project || !node.collection || !node.entityId) return null;
  return project[node.collection][node.entityId] ?? null;
}

function defaultDuplicateId(entityId: string) {
  return `${entityId}-copy`;
}

function withExplorerPlacement(tab: WorkbenchTab, explorerNodeId: string): WorkbenchTab {
  return {
    ...tab,
    resource: tab.resource
      ? { ...tab.resource, explorerNodeId }
      : { kind: 'project', stableId: tab.id, explorerNodeId },
  };
}

/** Compare only the evidence an author is approving, not graph refresh tokens.
 * Background refreshes can change generation or unrelated sources without
 * altering any incoming reference or the proposed atomic repair.
 */
function deletionReviewFingerprint(
  snapshot: NativeRendererGraphSnapshot,
  target: ReturnType<typeof recordTarget>,
  plan: ReturnType<typeof generateAuthoringRepairPlan>,
): string {
  const usages = nativeGraphUsages(snapshot.nativeGraph, target);
  return JSON.stringify({
    incompleteOwners: [...snapshot.nativeGraph.incompleteOwners].sort(),
    confirmed: usages.confirmed.map((edge) => JSON.stringify(edge)).sort(),
    occurrences: [...usages.possible, ...usages.recognized]
      .map((occurrence) => JSON.stringify(occurrence))
      .sort(),
    plan:
      plan.status === 'ready'
        ? { patches: plan.plan.patches, preview: plan.plan.preview, warnings: plan.plan.warnings }
        : { status: plan.status, reason: plan.reason },
  });
}

function EntityOperationDialog({
  state,
  project,
  onClose,
}: {
  state: EntityDialogState | null;
  project: AuthoringProject | null;
  onClose: () => void;
}) {
  const executeCommand = projectEdits.execute;
  const [forceDelete, setForceDelete] = useState(false);
  const fullGraphSnapshot = useCurrentAuthoringDependencyGraphSnapshot();
  const lastDisplayedGraphSnapshot = useDisplayedAuthoringDependencyGraphSnapshot();
  const graphError = useAuthoringDependencyGraphError();
  const scopedDeletionSnapshot = useScopedAuthoringDeletionGraphSnapshot(
    state?.collection ?? '',
    state?.entityId ?? '',
    forceDelete,
  );
  const graphSnapshot = fullGraphSnapshot ?? scopedDeletionSnapshot;
  // Background requery must not change the review surface or action state.
  // The current revision is reverified at confirmation, not on every render.
  const displayedGraphSnapshot = lastDisplayedGraphSnapshot ?? graphSnapshot;
  const unknownReferencesFromInvalidRecords = Boolean(
    displayedGraphSnapshot?.nativeGraph.incompleteOwners.some(
      (owner) => owner !== `${state?.collection}/${state?.entityId}`,
    ),
  );
  const projectDocument = useProjectStore((store) => store.document);
  const projectInstanceId = useProjectStore((store) => store.projectInstanceId);
  const projectRevision = useProjectStore((store) => store.projectRevision);
  const openTab = useWorkbenchStore((store) => store.openTab);
  const [id, setId] = useState('');
  const [label, setLabel] = useState('');
  const [description, setDescription] = useState('');
  const [tags, setTags] = useState<string[]>([]);
  const [color, setColor] = useState('');
  const [replacementByEdgeId, setReplacementByEdgeId] = useState<Record<string, string>>({});
  const [error, setError] = useState<string | null>(null);
  const [submitting, setSubmitting] = useState(false);
  const discardedDrafts = useRef<readonly DraftDirtyEntry[]>([]);

  useEffect(() => {
    setError(null);
    setForceDelete(false);
    setReplacementByEdgeId({});
    if (!state) return;
    const record = project && state.entityId ? project[state.collection][state.entityId] : null;
    if (state.action === 'duplicate') {
      setId(defaultDuplicateId(state.entityId ?? 'record'));
      setLabel(record ? `${record.label} Copy` : 'Copy');
      setDescription('');
      setTags([]);
      setColor('');
    } else if (state.action === 'rename') {
      setId(state.entityId ?? '');
      setLabel(record?.label ?? '');
      setDescription('');
      setTags([]);
      setColor('');
    } else if (state.action === 'metadata') {
      const editorMetadata = state.entityId
        ? recordEditorMetadata(project!, state.collection, state.entityId)
        : { tags: [] };
      setId(state.entityId ?? '');
      setLabel(record?.label ?? '');
      setDescription(record?.description ?? '');
      setTags(editorMetadata.tags);
      setColor(editorMetadata.color ?? '');
    }
  }, [project, state]);

  const tagSuggestions = useMemo(
    () => (project ? collectProjectTags(project, tags) : []),
    [project, tags],
  );

  if (!state || !project) return null;
  const activeState = state;
  const metadata = authoringCollectionMetadata[activeState.collection];
  const record = activeState.entityId
    ? project[activeState.collection][activeState.entityId]
    : null;
  const deleteEntityId = activeState.action === 'delete' ? activeState.entityId : undefined;
  const deleteTarget =
    deleteEntityId && activeState.action === 'delete'
      ? recordTarget(activeState.collection, deleteEntityId)
      : null;
  const deleteRepairEdges = deleteTarget
    ? authoringRepairEdgesForTarget(displayedGraphSnapshot, deleteTarget)
    : [];
  const replacementRequirements = deleteRepairEdges.filter(
    (edge) => edge.repair.kind === 'replacement-required',
  );
  const buildDeleteRepairPlan = (snapshot: typeof graphSnapshot, revision: number) => {
    if (activeState.action !== 'delete' || !activeState.entityId) return null;
    const deletePath = buildJsonPointer([activeState.collection, activeState.entityId]);
    const metadataPath = buildJsonPointer([
      'editor',
      'recordMetadata',
      activeState.collection,
      activeState.entityId,
    ]);
    return generateAuthoringRepairPlan({
      snapshot,
      projectInstanceId,
      projectRevision: revision,
      target: recordTarget(activeState.collection, activeState.entityId),
      deletePath,
      ...(projectDocument && hasJsonAtPointer(projectDocument, metadataPath)
        ? { metadataPath }
        : {}),
      replacements: replacementByEdgeId,
      force: forceDelete,
    });
  };
  const displayedRepairPlan = buildDeleteRepairPlan(
    displayedGraphSnapshot,
    displayedGraphSnapshot?.projectRevision ?? projectRevision,
  );

  async function finish(resultPromise: ReturnType<typeof executeCommand>, success: () => void) {
    const result = await resultPromise;
    const failure = result.diagnostics.find((diagnostic) => diagnostic.severity === 'error');
    if (!result.ok || failure) {
      setError(failure?.message ?? 'Command failed.');
      return;
    }
    success();
    onClose();
  }

  function tabFor(collection: AuthoringCollectionKey, entityId: string, title: string) {
    return buildDefaultRecordTab({
      id: `${collection}:${entityId}`,
      label: title,
      type: authoringCollectionMetadata[collection].nodeType,
      collection,
      entityId,
    });
  }

  function discardRecordDrafts(collection: AuthoringCollectionKey, entityId: string) {
    const workbench = useWorkbenchStore.getState();
    const matchingTabIds = Object.values(workbench.tabsById)
      .filter(
        (tab) =>
          tab.resource?.kind === 'record' &&
          tab.resource.collection === collection &&
          tab.resource.entityId === entityId,
      )
      .map((tab) => tab.id);
    discardedDrafts.current = Object.values(useDraftDirtyStore.getState().entriesByKey).filter(
      (draft) => matchingTabIds.includes(draft.tabId),
    );
    for (const tabId of matchingTabIds) useDraftDirtyStore.getState().clearDraftDirtyForTab(tabId);
  }

  function restoreDiscardedDrafts() {
    const drafts = discardedDrafts.current;
    discardedDrafts.current = [];
    for (const { key, ...draft } of drafts) useDraftDirtyStore.getState().setDraftDirty(key, draft);
  }

  function discardRecordTabs(collection: AuthoringCollectionKey, entityId: string) {
    const workbench = useWorkbenchStore.getState();
    for (const [groupId, group] of Object.entries(workbench.groupsById)) {
      const tabIds = group.tabIds.filter((tabId) => {
        const tab = workbench.tabsById[tabId];
        return (
          tab?.resource?.kind === 'record' &&
          tab.resource.collection === collection &&
          tab.resource.entityId === entityId
        );
      });
      if (tabIds.length > 0) workbench.discardTabs(groupId, tabIds);
    }
  }

  async function submit() {
    if (submitting) return;
    setSubmitting(true);
    try {
      const state = activeState;
      if (state.action === 'rename' && state.entityId) {
        const toId = id.trim();
        await finish(
          executeCommand({
            type: 'entity.renameId',
            label: `Rename ${state.collection}/${state.entityId}`,
            payload: {
              collection: state.collection,
              fromId: state.entityId,
              toId,
              label: label.trim() || undefined,
            },
            originSaveUnitId: structuralSaveUnitId(state.collection),
            persistencePolicy: 'auto-commit',
          }),
          () => {
            const tab = tabFor(state.collection, toId, label.trim() || toId);
            if (tab) openTab(tab);
          },
        );
      } else if (state.action === 'duplicate' && state.entityId) {
        const targetId = id.trim();
        await finish(
          executeCommand({
            type: 'entity.duplicateRecord',
            label: `Duplicate ${state.collection}/${state.entityId}`,
            payload: {
              collection: state.collection,
              sourceId: state.entityId,
              targetId,
              label: label.trim() || undefined,
            },
            originSaveUnitId: structuralSaveUnitId(state.collection),
            persistencePolicy: 'auto-commit',
          }),
          () => {
            const tab = tabFor(state.collection, targetId, label.trim() || targetId);
            if (tab) openTab(tab);
          },
        );
      } else if (state.action === 'delete' && state.entityId) {
        const target = recordTarget(state.collection, state.entityId);
        if (!displayedGraphSnapshot || displayedRepairPlan?.status !== 'ready') {
          setError('Reference information is not ready to confirm deletion.');
          return;
        }
        const reviewed = deletionReviewFingerprint(
          displayedGraphSnapshot,
          target,
          displayedRepairPlan,
        );
        // Recheck only when the user confirms, not on each background refresh.
        // Do not silently commit if new incoming references or required repairs
        // differ from the review the user actually accepted.
        await refreshAuthoringDependencyGraphProjectSources();
        const currentProject = useProjectStore.getState();
        if (
          currentProject.projectInstanceId !== projectInstanceId ||
          currentProject.projectRevision !== projectRevision
        ) {
          setError('The Project changed. Review the updated references before deleting.');
          return;
        }
        const verifiedSnapshot = currentAuthoringDeletionGraphSnapshot(
          state.collection,
          state.entityId,
          forceDelete,
        );
        const verifiedPlan = buildDeleteRepairPlan(verifiedSnapshot, projectRevision);
        if (!verifiedSnapshot || !verifiedPlan) {
          setError('References could not be verified. Deletion was not performed.');
          return;
        }
        if (deletionReviewFingerprint(verifiedSnapshot, target, verifiedPlan) !== reviewed) {
          setError('References changed. Review the updated repairs and confirm Delete again.');
          return;
        }
        if (verifiedPlan.status !== 'ready') {
          setError(verifiedPlan.reason);
          return;
        }
        // A confirmed structural deletion owns this record. Drop local drafts first
        // so their recovery overlay cannot recreate the removed record.
        discardRecordDrafts(state.collection, state.entityId);
        const result = await executeCommand({
          type: 'entity.deleteRecord',
          label: `Delete ${state.collection}/${state.entityId}`,
          payload: {
            collection: state.collection,
            entityId: state.entityId,
            force: forceDelete,
            replacements: replacementByEdgeId,
          },
          originSaveUnitId: structuralSaveUnitId(state.collection),
          persistencePolicy: 'auto-commit',
        });
        const failure = result.diagnostics.find((diagnostic) => diagnostic.severity === 'error');
        if (!result.ok || failure) {
          restoreDiscardedDrafts();
          setError(failure?.message ?? 'Command failed.');
        } else {
          // The native structural command has already committed its physical
          // transaction before acknowledging success. No second persistence
          // event will follow; close the dialog and discard obsolete tabs now.
          discardedDrafts.current = [];
          discardRecordTabs(state.collection, state.entityId);
          onClose();
        }
      } else if (state.action === 'metadata' && state.entityId) {
        await finish(
          executeCommand({
            type: 'entity.updateMetadata',
            label: `Update ${state.collection}/${state.entityId}`,
            payload: {
              collection: state.collection,
              entityId: state.entityId,
              label: label.trim(),
              description: description.trim() || undefined,
              tags,
              color: color.trim() || null,
            },
            originSaveUnitId: recordSaveUnitId(state.collection, state.entityId),
            persistencePolicy: 'manual-save',
          }),
          () => undefined,
        );
      }
    } catch (error) {
      restoreDiscardedDrafts();
      setError(error instanceof Error ? error.message : 'Command failed.');
    } finally {
      setSubmitting(false);
    }
  }

  const title =
    state.action === 'rename'
      ? `Rename ${state.entityId}`
      : state.action === 'duplicate'
        ? `Duplicate ${state.entityId}`
        : state.action === 'delete'
          ? `Delete ${state.entityId}`
          : `Edit ${state.entityId}`;

  return (
    <Dialog
      open
      onOpenChange={(open) => {
        if (open) return;
        // Keep the dialog mounted while a native transaction is in flight.
        if (submitting) return;
        onClose();
      }}
    >
      <DialogPopup key={`${state.action}:${state.collection}:${state.entityId ?? ''}`}>
        <DialogTitle>{title}</DialogTitle>
        <DialogDescription>
          {state.action === 'delete'
            ? forceDelete
              ? 'Force Delete removes only this record and leaves validation to report missing references.'
              : 'Review the reference repairs below, then confirm one atomic delete-and-repair transaction.'
            : `Edit base metadata for ${metadata.label}.`}
        </DialogDescription>
        <div className="space-y-3">
          {error ? (
            <div className="rounded border border-destructive/40 bg-destructive/10 p-2 text-xs text-destructive">
              {error}
            </div>
          ) : null}
          {state.action === 'delete' ? (
            <div className="space-y-3 text-sm">
              {!displayedGraphSnapshot ? (
                <p className="rounded border p-2 text-xs text-muted-foreground">
                  {graphError ? 'Reference list unavailable.' : 'Checking references…'}
                </p>
              ) : deleteRepairEdges.length > 0 ? (
                <div className="rounded border p-2 text-xs">
                  <div className="font-medium">
                    Referenced by {deleteRepairEdges.length} semantic usage
                    {deleteRepairEdges.length === 1 ? '' : 's'}:
                  </div>
                  <div className="mt-2 max-h-32 space-y-1 overflow-auto font-mono text-[10px] text-muted-foreground">
                    {deleteRepairEdges.map((edge) => (
                      <div key={edge.id}>
                        {edge.role}: {edge.sourcePath}
                      </div>
                    ))}
                  </div>
                  {!forceDelete && displayedRepairPlan?.status === 'ready' ? (
                    <div className="mt-3 space-y-1">
                      <div className="font-medium">
                        Planned repairs ({displayedRepairPlan.plan.preview.length})
                      </div>
                      {displayedRepairPlan.plan.preview.map((item) => (
                        <div key={item.edgeId}>
                          {item.action}: {item.sourcePath}
                        </div>
                      ))}
                      {displayedRepairPlan.plan.warnings.map((warning) => (
                        <div key={warning} className="text-warning-foreground">
                          {warning}
                        </div>
                      ))}
                    </div>
                  ) : !forceDelete && displayedRepairPlan?.status !== 'ready' ? (
                    <p className="mt-3 text-warning-foreground">
                      {displayedRepairPlan?.reason ?? 'Repair planning is unavailable.'}
                    </p>
                  ) : null}
                  {!forceDelete
                    ? replacementRequirements.map((edge) => {
                        const collection =
                          edge.repair.kind === 'replacement-required'
                            ? edge.repair.collection
                            : null;
                        if (!collection) return null;
                        const options = Object.entries(project[collection]).filter(
                          ([candidateId]) =>
                            collection !== activeState.collection ||
                            candidateId !== activeState.entityId,
                        );
                        return (
                          <div key={edge.id} className="mt-3 space-y-1">
                            <Label>Replacement for {edge.sourcePath}</Label>
                            <Select
                              value={replacementByEdgeId[edge.id] ?? ''}
                              onValueChange={(value) =>
                                setReplacementByEdgeId((current) => ({
                                  ...current,
                                  [edge.id]: String(value),
                                }))
                              }
                            >
                              {options.map(([candidateId, candidate]) => (
                                <SelectItem key={candidateId} value={candidateId}>
                                  {candidate.label} ({candidateId})
                                </SelectItem>
                              ))}
                            </Select>
                          </div>
                        );
                      })
                    : null}
                </div>
              ) : (
                <p className="rounded border p-2 text-xs text-muted-foreground">
                  {unknownReferencesFromInvalidRecords
                    ? 'No references from valid records are known to point to this record.'
                    : 'No references point to this record.'}
                </p>
              )}
              {unknownReferencesFromInvalidRecords && !forceDelete ? (
                <p className="text-xs text-warning-foreground">
                  Another record is invalid, so its references cannot be verified. Force Delete is
                  available, but may leave references to this record that must be repaired later.
                </p>
              ) : null}
              {(deleteRepairEdges.length > 0 || unknownReferencesFromInvalidRecords) && (
                <label className="flex items-center gap-2 text-xs">
                  <input
                    type="checkbox"
                    checked={forceDelete}
                    onChange={(event) => setForceDelete(event.currentTarget.checked)}
                  />
                  Force delete and let validation report missing references
                </label>
              )}
              {unknownReferencesFromInvalidRecords && forceDelete ? (
                <p className="text-xs text-warning-foreground">
                  Invalid records may still reference this record. Force Delete does not repair
                  those unknown references.
                </p>
              ) : null}
            </div>
          ) : (
            <>
              {state.action !== 'metadata' ? (
                <div className="space-y-1">
                  <Label htmlFor="entity-id">ID</Label>
                  <Input
                    id="entity-id"
                    value={id}
                    onChange={(event) => setId(event.currentTarget.value)}
                    placeholder="lowercase-kebab-id"
                  />
                </div>
              ) : null}
              <div className="space-y-1">
                <Label htmlFor="entity-label">Label</Label>
                <Input
                  id="entity-label"
                  value={label}
                  onChange={(event) => setLabel(event.currentTarget.value)}
                />
              </div>
              {state.action === 'metadata' && record ? (
                <>
                  <div className="space-y-1">
                    <Label htmlFor="entity-description">Description</Label>
                    <Input
                      id="entity-description"
                      value={description}
                      onChange={(event) => setDescription(event.currentTarget.value)}
                    />
                  </div>
                  <div className="space-y-1">
                    <Label htmlFor="entity-tags">Tags</Label>
                    <TagInput
                      id="entity-tags"
                      value={tags}
                      onChange={setTags}
                      suggestions={tagSuggestions}
                      placeholder="Add tag"
                    />
                  </div>
                  <div className="space-y-1">
                    <Label htmlFor="entity-color">Color</Label>
                    <Input
                      id="entity-color"
                      value={color}
                      onChange={(event) => setColor(event.currentTarget.value)}
                      placeholder="#8b5cf6 or empty"
                    />
                  </div>
                </>
              ) : null}
            </>
          )}
        </div>
        <div className="flex justify-end gap-2">
          <Button variant="ghost" onClick={onClose} disabled={submitting}>
            Cancel
          </Button>
          <Button
            variant={state.action === 'delete' ? 'destructive' : 'default'}
            onClick={submit}
            disabled={
              submitting || (state.action === 'delete' && displayedRepairPlan?.status !== 'ready')
            }
          >
            {submitting ? 'Saving…' : state.action === 'delete' ? 'Delete' : 'Apply'}
          </Button>
        </div>
      </DialogPopup>
    </Dialog>
  );
}

function ProjectHeading({ projectName }: { projectName: string }) {
  const openTab = useWorkbenchStore((state) => state.openTab);
  const followActiveTab = useProjectExplorerStore((state) => state.followActiveTab);
  const organizeByChapter = useProjectExplorerStore((state) => state.organizeByChapter);
  const groupUnassignedItems = useProjectExplorerStore((state) => state.groupUnassignedItems);
  const hideEmptyCategories = useProjectExplorerStore((state) => state.hideEmptyCategories);
  const showInfoOnHover = useProjectExplorerStore((state) => state.showInfoOnHover);
  const setFollowActiveTab = useProjectExplorerStore((state) => state.setFollowActiveTab);
  const setOrganizeByChapter = useProjectExplorerStore((state) => state.setOrganizeByChapter);
  const setGroupUnassignedItems = useProjectExplorerStore((state) => state.setGroupUnassignedItems);
  const setHideEmptyCategories = useProjectExplorerStore((state) => state.setHideEmptyCategories);
  const setShowInfoOnHover = useProjectExplorerStore((state) => state.setShowInfoOnHover);
  const executeCommand = projectEdits.execute;
  const { t } = useTranslation('workspace');

  async function setOption(payload: {
    followActiveTab?: boolean;
    organizeByChapter?: boolean;
    groupUnassignedItems?: boolean;
    hideEmptyCategories?: boolean;
    showInfoOnHover?: boolean;
  }) {
    const result = await executeCommand({
      type: 'project.setExplorerOptions',
      label: 'Update explorer options',
      payload,
      ...MUTATION_SURFACE_ATTRIBUTIONS.explorerOptionsAndVisibility,
    });
    if (!result.ok) return;
    if (payload.followActiveTab !== undefined) setFollowActiveTab(payload.followActiveTab);
    if (payload.organizeByChapter !== undefined) setOrganizeByChapter(payload.organizeByChapter);
    if (payload.groupUnassignedItems !== undefined)
      setGroupUnassignedItems(payload.groupUnassignedItems);
    if (payload.hideEmptyCategories !== undefined)
      setHideEmptyCategories(payload.hideEmptyCategories);
    if (payload.showInfoOnHover !== undefined) setShowInfoOnHover(payload.showInfoOnHover);
  }

  return (
    <div className="flex items-center gap-2 border-b px-2 py-2">
      <div
        className="min-w-0 flex-1 truncate text-xs font-semibold uppercase tracking-wide text-muted-foreground"
        title={projectName}
      >
        {projectName}
      </div>
      <Menu>
        <MenuTrigger
          className="inline-flex h-6 w-6 items-center justify-center rounded-md hover:bg-accent"
          aria-label="Project explorer menu"
        >
          <MoreHorizontal className="h-3.5 w-3.5" />
        </MenuTrigger>
        <MenuPopup className="w-auto min-w-56">
          <MenuItem
            className="whitespace-nowrap"
            onClick={() => openTab(buildProjectSettingsTab())}
          >
            <Settings /> Project Settings…
          </MenuItem>
          <MenuItem className="whitespace-nowrap" onClick={() => openTab(buildLocalizationTab())}>
            <Languages /> Localization…
          </MenuItem>
          <MenuItem className="whitespace-nowrap" onClick={() => openTab(buildTypographyTab())}>
            Typography…
          </MenuItem>
          <MenuItem
            className="whitespace-nowrap"
            onClick={() => openTab(buildProjectChaptersTab())}
          >
            <FolderOpen /> Manage Chapters…
          </MenuItem>
          <MenuItem className="whitespace-nowrap" onClick={() => openTab(buildProjectTagsTab())}>
            <Tags /> Manage Tags…
          </MenuItem>
          <MenuSeparator />
          <DropdownMenuCheckboxItem
            className="whitespace-nowrap"
            checked={showInfoOnHover}
            onCheckedChange={(checked) => setOption({ showInfoOnHover: Boolean(checked) })}
          >
            Show Info on Hover
          </DropdownMenuCheckboxItem>
          <DropdownMenuCheckboxItem
            className="whitespace-nowrap"
            checked={hideEmptyCategories}
            onCheckedChange={(checked) => setOption({ hideEmptyCategories: Boolean(checked) })}
          >
            {t('projectExplorer.options.hideEmptyCategories')}
          </DropdownMenuCheckboxItem>
          <MenuSeparator />
          <DropdownMenuCheckboxItem
            className="whitespace-nowrap"
            checked={followActiveTab}
            onCheckedChange={(checked) => setOption({ followActiveTab: Boolean(checked) })}
          >
            Follow Active Tab
          </DropdownMenuCheckboxItem>
          <MenuSeparator />
          <DropdownMenuCheckboxItem
            className="whitespace-nowrap"
            checked={organizeByChapter}
            onCheckedChange={(checked) => setOption({ organizeByChapter: Boolean(checked) })}
          >
            Organize by Chapter
          </DropdownMenuCheckboxItem>
          <DropdownMenuCheckboxItem
            className="whitespace-nowrap"
            checked={groupUnassignedItems}
            disabled={!organizeByChapter}
            onCheckedChange={(checked) => setOption({ groupUnassignedItems: Boolean(checked) })}
          >
            Group Unassigned Items
          </DropdownMenuCheckboxItem>
        </MenuPopup>
      </Menu>
    </div>
  );
}

function ProjectExplorerHoverDetails({
  state,
  project,
}: {
  state: HoverDetailsState | null;
  project: AuthoringProject | null;
}) {
  if (!state || !project) return null;
  const node = state.node;
  const record = recordForNode(project, node);
  const collection = node.collection;
  const metadata =
    collection && node.entityId
      ? recordEditorMetadata(project, collection, node.entityId)
      : { tags: [] };
  const tagByKey = new Map(collectProjectTags(project, metadata.tags).map((tag) => [tag.key, tag]));
  const alignedTop = state.y - 4;
  const top =
    typeof window === 'undefined'
      ? alignedTop
      : Math.max(48, Math.min(alignedTop, window.innerHeight - 220));
  return (
    <div
      className="pointer-events-none fixed z-50 w-72 rounded-r-md border bg-popover p-2 text-xs text-popover-foreground shadow-lg"
      style={{ left: state.x, top }}
    >
      <div className="min-w-0">
        <div className="truncate text-sm font-medium">{node.label}</div>
        <div className="mt-1 font-mono text-[10px] text-muted-foreground">{node.id}</div>
      </div>
      {collection ? (
        <div className="mt-3 grid grid-cols-[4rem_1fr] gap-x-2 gap-y-1">
          <div className="text-muted-foreground">Type</div>
          <div>
            {authoringCollectionMetadata[collection as AuthoringCollectionKey]?.singularLabel ??
              collection}
          </div>
          {node.entityId ? (
            <>
              <div className="text-muted-foreground">ID</div>
              <div className="truncate font-mono">{node.entityId}</div>
            </>
          ) : null}
        </div>
      ) : null}
      {record?.description ? (
        <div className="mt-3 line-clamp-3 text-muted-foreground">{record.description}</div>
      ) : null}
      {record ? (
        <div className="mt-3">
          <div className="mb-1 text-muted-foreground">Tags</div>
          {metadata.tags.length ? (
            <div className="flex flex-wrap gap-1">
              {metadata.tags.map((tag) => {
                const summary = tagByKey.get(normalizeTagKey(tag));
                return (
                  <TagBadge
                    key={tag}
                    name={tag}
                    color={summary?.color ?? 'tag-slate'}
                    className="text-[10px]"
                  />
                );
              })}
            </div>
          ) : (
            <div className="text-muted-foreground">No tags</div>
          )}
        </div>
      ) : null}
      {node.count !== undefined ? (
        <div className="mt-3 text-muted-foreground">
          {node.count} item{node.count === 1 ? '' : 's'}
        </div>
      ) : null}
    </div>
  );
}

function ExplorerContextMenu({
  state,
  project,
  onClose,
  openDialog,
  openCreateWizard,
  showAlert,
}: {
  state: ContextMenuState | null;
  project: AuthoringProject | null;
  onClose: () => void;
  openDialog: (state: EntityDialogState) => void;
  openCreateWizard: (state: NewEntityWizardState) => void;
  showAlert: (alert: ExplorerAlert) => void;
}) {
  const { t } = useTranslation('workspace');
  const openTab = useWorkbenchStore((store) => store.openTab);
  const graphSnapshot = useCurrentAuthoringDependencyGraphSnapshot();
  const setSearchAndSourceResults = useEntityUsagesStore(
    (store) => store.setSearchAndSourceResults,
  );
  const setActiveBottomPanel = useBottomPanelStore((store) => store.setActivePanelId);
  const setStatusMessage = useWorkspaceStore((store) => store.setStatusMessage);
  const setActiveNodeId = useProjectExplorerStore((store) => store.setActiveNodeId);
  const projectFilePath = useProjectStore((store) => store.projectFilePath);
  const projectSessionId = useProjectStore((store) => store.projectSessionId);
  const executeCommand = projectEdits.execute;
  const setHiddenCollectionKeys = useProjectExplorerStore((store) => store.setHiddenCollectionKeys);
  const hiddenCollectionKeys = useProjectExplorerStore((store) => store.hiddenCollectionKeys);
  const chapters = useProjectExplorerStore((store) => store.chapters);

  useEffect(() => {
    if (!state) return;
    const close = () => onClose();
    window.addEventListener('click', close);
    window.addEventListener('keydown', close);
    return () => {
      window.removeEventListener('click', close);
      window.removeEventListener('keydown', close);
    };
  }, [onClose, state]);

  if (!state || !project || !state.node.collection) return null;
  const activeProject = project;
  const node = state.node;
  const collection = node.collection as AuthoringCollectionKey;
  const isHidden = hiddenCollectionKeys.includes(collection);
  const collective = node.kind === 'collective-collection';
  const assignDisabled =
    Object.keys(chapters.records).length === 0 ||
    collectiveCollectionSet.has(collection) ||
    !node.entityId;

  async function run(
    command: Omit<CommandRequest, 'originSaveUnitId' | 'persistencePolicy'>,
    attribution: Pick<CommandRequest, 'originSaveUnitId' | 'persistencePolicy'> = {
      ...MUTATION_SURFACE_ATTRIBUTIONS.explorerOptionsAndVisibility,
    },
  ) {
    const result = await executeCommand({ ...command, ...attribution });
    const failure = result.diagnostics.find((diagnostic) => diagnostic.severity === 'error');
    if (failure) setStatusMessage(failure.message);
    return result.ok && !failure;
  }

  async function hideCollection(nextHidden: boolean) {
    const keys = nextHidden
      ? [...hiddenCollectionKeys, collection]
      : hiddenCollectionKeys.filter((key) => key !== collection);
    if (
      await run({
        type: 'project.setHiddenCollections',
        label: 'Update hidden categories',
        payload: { hiddenCollectionKeys: keys },
      })
    )
      setHiddenCollectionKeys(keys);
  }

  function openNode() {
    if (collective) {
      setActiveNodeId(node.id);
      if (collection === 'assets') openTab(withExplorerPlacement(buildAssetsEditorTab(), node.id));
      else if (collection === 'tests')
        openTab(withExplorerPlacement(buildTestsEditorTab(), node.id));
      else if (collection === 'variables')
        openTab(withExplorerPlacement(buildVariablesEditorTab(), node.id));
      return;
    }
    if (!node.entityId) return;
    setActiveNodeId(node.id);
    const tab = buildDefaultRecordTab({
      id: `${collection}:${node.entityId}`,
      label: node.label,
      type: authoringCollectionMetadata[collection].nodeType,
      collection,
      entityId: node.entityId,
    });
    if (tab) openTab(withExplorerPlacement(tab, node.id));
  }

  async function importAssetsFromFolder(animation = false) {
    if (!projectFilePath || !projectSessionId) {
      const message = 'Save the project before importing assets.';
      setStatusMessage(message);
      showAlert({ title: 'Asset import unavailable', message });
      return;
    }
    const result = await window.noveltea.importAssets(projectSessionId, {
      allowMultiple: true,
      ...(animation ? { animation: { frameDurationMs: 100 } } : {}),
    });
    if (!result.success || result.assets.length === 0) {
      const message = result.error ?? result.diagnostics[0]?.message ?? 'Asset import canceled.';
      setStatusMessage(message);
      if (result.error || result.diagnostics.some((diagnostic) => diagnostic.severity === 'error'))
        showAlert({ title: 'Asset import failed', message });
      return;
    }
    const applied = await run(
      {
        type: 'asset.importFiles',
        label: animation
          ? t('animationEditor.import')
          : `Import ${result.assets.length} asset${result.assets.length === 1 ? '' : 's'}`,
        payload: {
          assets: result.assets,
          animation: result.animation,
          fileOrigin: 'copied-by-import',
        },
      },
      {
        ...MUTATION_SURFACE_ATTRIBUTIONS.assetImport,
      },
    );
    if (!applied) {
      await window.noveltea.trashProjectAssetFiles(
        projectSessionId,
        result.assets.map((asset) => asset.projectRelativePath),
      );
    }
  }

  async function findNodeUsages() {
    if (!node.entityId) return;
    if (!graphSnapshot) {
      setStatusMessage('Native dependency graph is refreshing; Find Usages is not ready.');
      return;
    }
    const target = referenceTargetFromEntity({ collection, entityId: node.entityId });
    const record = activeProject[collection][node.entityId];
    const aliases =
      collection === 'assets' && record ? parseAssetData(record.data)?.aliases : undefined;
    const searchResults = searchProjectIndex(
      buildNativeProjectSearchIndex(activeProject, graphSnapshot!),
      {
        referencesTo: [target],
        aliases,
        tokenMode: 'all',
        sort: { kind: 'label' },
      },
    ).results;
    const sourceUsages = graphSnapshot
      ? semanticUsagesForTarget(graphSnapshot, target).filter(
          (usage) => usage.sourceReferenceClassification !== undefined,
        )
      : [];
    setSearchAndSourceResults(target, searchResults, sourceUsages);
    setActiveBottomPanel('references');
  }

  const itemClass =
    'flex w-full items-center gap-2 rounded px-2 py-1.5 text-left text-xs hover:bg-accent';
  return (
    <div
      className="fixed z-50 min-w-44 rounded-md border bg-popover p-1 text-popover-foreground shadow-lg"
      style={{ left: state.x, top: state.y }}
      onClick={(event) => event.stopPropagation()}
    >
      {node.kind === 'record' ? (
        <>
          <button
            className={itemClass}
            onClick={() => {
              openNode();
              onClose();
            }}
          >
            <File className="h-3.5 w-3.5" /> Open
          </button>
          {collection === 'assets' &&
          node.entityId &&
          parseAssetData(activeProject.assets[node.entityId]?.data)?.kind === 'video' ? (
            <button
              className={itemClass}
              onClick={() => {
                const targetId = node.entityId!;
                void createAnimationFromVideoAsset(targetId).then(
                  ({ result, animationId, label }) => {
                    if (!result.ok) return;
                    const nextTab = buildDefaultRecordTab({
                      id: `animations:${animationId}`,
                      label,
                      type: 'animation',
                      collection: 'animations',
                      entityId: animationId,
                    });
                    if (nextTab) openTab(nextTab);
                  },
                );
                onClose();
              }}
            >
              <Film className="h-3.5 w-3.5" /> {t('stageInspector.visual.createAnimationFromVideo')}
            </button>
          ) : null}
          <button
            className={itemClass}
            onClick={() => {
              if (node.entityId)
                openDialog({ action: 'metadata', collection, entityId: node.entityId });
              onClose();
            }}
          >
            <Palette className="h-3.5 w-3.5" /> Edit Metadata
          </button>
          <button
            className={itemClass}
            onClick={() => {
              if (node.entityId)
                openDialog({ action: 'rename', collection, entityId: node.entityId });
              onClose();
            }}
          >
            <FileCode className="h-3.5 w-3.5" /> Rename ID
          </button>
          <button
            className={itemClass}
            onClick={() => {
              if (node.entityId)
                openDialog({ action: 'duplicate', collection, entityId: node.entityId });
              onClose();
            }}
          >
            <Copy className="h-3.5 w-3.5" /> Duplicate
          </button>
          <button
            className={itemClass}
            disabled={assignDisabled}
            onClick={() => {
              if (node.entityId)
                openTab(
                  buildProjectChaptersTab({
                    collection,
                    entityId: node.entityId,
                    label: node.label,
                  }),
                );
              onClose();
            }}
          >
            <FolderOpen className="h-3.5 w-3.5" /> Assign Chapters…
          </button>
          <button
            className={itemClass}
            onClick={() => {
              void findNodeUsages();
              onClose();
            }}
          >
            <Search className="h-3.5 w-3.5" /> Find Usages
          </button>
          <div className="my-1 h-px bg-border" />
          <button
            className={`${itemClass} text-destructive`}
            onClick={() => {
              if (node.entityId)
                openDialog({ action: 'delete', collection, entityId: node.entityId });
              onClose();
            }}
          >
            <Trash2 className="h-3.5 w-3.5" /> Delete
          </button>
        </>
      ) : node.kind === 'chapter-folder' && node.chapterId ? (
        <>
          <button
            className={itemClass}
            onClick={() => {
              openTab(buildProjectChaptersTab());
              onClose();
            }}
          >
            <FolderOpen className="h-3.5 w-3.5" /> Manage Chapters…
          </button>
        </>
      ) : (
        <>
          {collective ? (
            <button
              className={itemClass}
              onClick={() => {
                openNode();
                onClose();
              }}
            >
              <File className="h-3.5 w-3.5" /> Open
            </button>
          ) : null}
          {collection === 'assets' ? (
            <button
              className={itemClass}
              onClick={() => {
                openTab(buildImageGenerationTab());
                onClose();
              }}
            >
              <FilePlus2 className="h-3.5 w-3.5" /> Generate Image
            </button>
          ) : null}
          {collection === 'assets' ? (
            <button
              className={itemClass}
              onClick={() => {
                void importAssetsFromFolder();
                onClose();
              }}
            >
              <FilePlus2 className="h-3.5 w-3.5" /> Import Assets
            </button>
          ) : null}
          {collection === 'animations' ? (
            <button
              className={itemClass}
              onClick={() => {
                void importAssetsFromFolder(true);
                onClose();
              }}
            >
              <FilePlus2 className="h-3.5 w-3.5" /> {t('animationEditor.import')}
            </button>
          ) : null}
          {!collective ? (
            <button
              className={itemClass}
              onClick={() => {
                openCreateWizard({ collection });
                onClose();
              }}
            >
              <FilePlus2 className="h-3.5 w-3.5" /> Create{' '}
              {authoringCollectionMetadata[collection].singularLabel}
            </button>
          ) : null}
          <div className="my-1 h-px bg-border" />
          <button
            className={itemClass}
            onClick={() => {
              void hideCollection(!isHidden);
              onClose();
            }}
          >
            {isHidden ? 'Unhide Category' : 'Hide Category'}
          </button>
        </>
      )}
    </div>
  );
}

const ProjectExplorerItem = memo(function ProjectExplorerItemView({
  node,
  project,
  depth = 0,
  onContextMenu,
  onHoverDetails,
  getHoverDetailsX,
}: {
  node: ProjectExplorerNode;
  project: AuthoringProject | null;
  depth?: number;
  onContextMenu: (state: ContextMenuState) => void;
  onHoverDetails: (state: HoverDetailsState | null) => void;
  getHoverDetailsX: () => number | null;
}) {
  const { t } = useTranslation('workspace');
  const sessionId = useProjectStore((state) => state.projectSessionId);
  const isVideo =
    node.collection === 'assets' &&
    !!node.entityId &&
    project?.assets[node.entityId]?.data.kind === 'video';
  const preparation = useVideoPreparation(
    sessionId,
    node.entityId,
    !!isVideo,
    false,
    isVideo && node.entityId ? project?.assets[node.entityId]?.data.contentHash : undefined,
  );
  const selectedId = useWorkspaceStore((state) => state.selectedAssetId);
  const setSelectedId = useWorkspaceStore((state) => state.setSelectedAssetId);
  const expandedNodeIds = useProjectExplorerStore((state) => state.expandedNodeIds);
  const followExpandedNodeIds = useProjectExplorerStore((state) => state.followExpandedNodeIds);
  const activeNodeId = useProjectExplorerStore((state) => state.activeNodeId);
  const setActiveNodeId = useProjectExplorerStore((state) => state.setActiveNodeId);
  const toggleExpanded = useProjectExplorerStore((state) => state.toggleExpanded);
  const suppressFollowNodeId = useProjectExplorerStore((state) => state.suppressFollowNodeId);
  const openTab = useWorkbenchStore((state) => state.openTab);
  const manuallyExpanded = expandedNodeIds.includes(node.id);
  const followExpanded = followExpandedNodeIds.includes(node.id);
  const expanded = manuallyExpanded || followExpanded;
  const collection = node.collection;
  const canDragToCanvas =
    node.kind === 'record' &&
    !!node.entityId &&
    (collection === 'animations' ||
      collection === 'compositions' ||
      collection === 'characters' ||
      collection === 'interactables' ||
      (collection === 'materials' &&
        project !== null &&
        resolveMaterialData(project, node.entityId).data?.role === 'engine-2d') ||
      (collection === 'assets' &&
        (project?.assets[node.entityId]?.data.kind === 'image' ||
          project?.assets[node.entityId]?.data.kind === 'video' ||
          project?.assets[node.entityId]?.data.kind === 'model')));
  const visual = collection
    ? visualForCollection(collection)
    : node.kind === 'hidden-root'
      ? hiddenVisual
      : chapterVisual;
  const Icon =
    node.kind === 'chapter-folder' ||
    node.kind === 'all-folder' ||
    node.kind === 'unassigned-folder'
      ? chapterVisual.icon
      : visual.icon;
  const recordMetadata =
    project && node.collection && node.entityId
      ? recordEditorMetadata(project, node.collection, node.entityId)
      : { tags: [] };
  const canExpand = node.expandable && (node.children?.length ?? 0) > 0;
  const openable = node.kind === 'record' || node.kind === 'collective-collection';
  const inert = !openable && !canExpand;
  const clickSelectionId =
    node.entityId && node.collection ? `${node.collection}:${node.entityId}` : node.id;
  const selected = activeNodeId ? activeNodeId === node.id : selectedId === clickSelectionId;
  const dimClass = node.dimmed ? 'opacity-55' : '';
  const inertClass =
    inert && !node.dimmed ? 'text-muted-foreground/80 hover:text-muted-foreground' : '';
  const cursorClass = openable || canExpand ? 'cursor-pointer' : 'cursor-default';
  const diagnosticSeverity = useWorkspaceStore((state) =>
    diagnosticSeverityForRecord(state.diagnostics, node.collection, node.entityId),
  );
  const diagnosticClass =
    diagnosticSeverity === 'error'
      ? 'text-destructive'
      : diagnosticSeverity === 'warning'
        ? 'text-amber-500'
        : '';
  const isCategory = node.kind === 'collection' || node.kind === 'collective-collection';
  const warningCount = useWorkspaceStore((state) =>
    isCategory ? diagnosticCountsForCollection(state.diagnostics, node.collection).warning : 0,
  );
  const errorCount = useWorkspaceStore((state) =>
    isCategory ? diagnosticCountsForCollection(state.diagnostics, node.collection).error : 0,
  );
  const categoryDiagnosticCounts = { warning: warningCount, error: errorCount };

  function openNode() {
    if (
      node.kind === 'empty-root' ||
      node.kind === 'hidden-root' ||
      node.kind === 'collection' ||
      node.kind === 'chapter-folder' ||
      node.kind === 'all-folder' ||
      node.kind === 'unassigned-folder'
    ) {
      if (canExpand) {
        if (expanded) suppressFollowNodeId(node.id);
        if (!followExpanded || manuallyExpanded) toggleExpanded(node.id);
      }
      return;
    }
    if (node.kind === 'collective-collection' && node.collection) {
      setSelectedId(node.id);
      setActiveNodeId(node.id);
      if (node.collection === 'assets')
        openTab(withExplorerPlacement(buildAssetsEditorTab(), node.id));
      else if (node.collection === 'tests')
        openTab(withExplorerPlacement(buildTestsEditorTab(), node.id));
      else if (node.collection === 'variables')
        openTab(withExplorerPlacement(buildVariablesEditorTab(), node.id));
      return;
    }
    if (node.kind === 'record' && node.collection && node.entityId) {
      const targetId = `${node.collection}:${node.entityId}`;
      setSelectedId(targetId);
      setActiveNodeId(node.id);
      const tab = buildDefaultRecordTab({
        id: targetId,
        label: node.label,
        type: authoringCollectionMetadata[node.collection].nodeType,
        collection: node.collection,
        entityId: node.entityId,
      });
      if (tab) openTab(withExplorerPlacement(tab, node.id));
    }
  }

  return (
    <div>
      <button
        type="button"
        data-explorer-node-id={node.id}
        draggable={canDragToCanvas}
        onDragStart={(event) => {
          const record = {
            projectInstanceId: useProjectStore.getState().projectInstanceId,
            collection,
            id: node.entityId,
          };
          if (!canDragToCanvas || !isCanvasDropRecord(record)) {
            event.preventDefault();
            return;
          }
          event.dataTransfer.effectAllowed = 'copy';
          event.dataTransfer.setData(CANVAS_DROP_MIME, JSON.stringify(record));
          onHoverDetails(null);
        }}
        aria-expanded={canExpand ? expanded : undefined}
        className={`group flex h-7 w-full min-w-0 items-center gap-1 rounded-sm px-2 py-1 text-left text-sm transition-colors hover:bg-accent ${cursorClass} ${selected ? 'bg-accent text-accent-foreground' : ''} ${inertClass} ${dimClass}`}
        style={{ paddingLeft: `${8 + depth * 14}px` }}
        onClick={openNode}
        onFocus={() => {
          if (isVideo) preparation.request();
        }}
        onMouseEnter={(event) => {
          if (isVideo) preparation.request();
          if (!project) return;
          const rect = event.currentTarget.getBoundingClientRect();
          onHoverDetails({ node, x: getHoverDetailsX() ?? rect.right, y: rect.top });
        }}
        onMouseLeave={() => onHoverDetails(null)}
        onContextMenu={(event) => {
          event.preventDefault();
          onContextMenu({ node, x: event.clientX, y: event.clientY });
        }}
      >
        {canExpand ? (
          expanded ? (
            <ChevronDown className="h-3.5 w-3.5 shrink-0 text-muted-foreground" />
          ) : (
            <ChevronRight className="h-3.5 w-3.5 shrink-0 text-muted-foreground" />
          )
        ) : (
          <span className="w-3.5 shrink-0" />
        )}
        <Icon
          className={`h-3.5 w-3.5 shrink-0 ${diagnosticClass || (node.kind === 'chapter-folder' && node.chapterId ? chapterVisual.colorClassName : visual.colorClassName)}`}
        />
        {node.kind === 'chapter-folder' && node.chapterId ? (
          <span
            className="h-2 w-2 shrink-0 rounded-full border"
            style={{
              backgroundColor:
                editorProjectStateFromProject(project).chapters.records[node.chapterId]?.color ??
                'transparent',
            }}
          />
        ) : null}
        {recordMetadata.color ? (
          <span
            className="h-2 w-2 shrink-0 rounded-full border"
            style={{ backgroundColor: recordMetadata.color }}
          />
        ) : null}
        <span className={`truncate ${diagnosticClass}`}>{node.label}</span>
        {isVideo && preparation.status ? (
          <span
            className="ml-1 shrink-0 text-[10px] text-muted-foreground"
            title={preparation.status.message}
          >
            {t(`videoPreparation.${preparation.status.state}`)}
          </span>
        ) : null}
        {recordMetadata.tags.length ? (
          <Badge variant="outline" className="ml-1 h-4 px-1 text-[9px]">
            {recordMetadata.tags.length}
          </Badge>
        ) : null}
        {node.count !== undefined ||
        categoryDiagnosticCounts.warning > 0 ||
        categoryDiagnosticCounts.error > 0 ? (
          <span className="ml-auto flex shrink-0 items-center gap-1">
            {categoryDiagnosticCounts.warning > 0 ? (
              <Badge
                className="size-4 justify-center rounded-full border-transparent bg-amber-500 p-0 font-mono text-[10px] font-normal leading-none text-black shadow-none"
                aria-label={`${categoryDiagnosticCounts.warning} warnings`}
                title={`${categoryDiagnosticCounts.warning} warnings`}
              >
                {categoryDiagnosticCounts.warning}
              </Badge>
            ) : null}
            {categoryDiagnosticCounts.error > 0 ? (
              <Badge
                variant="destructive"
                className="size-4 justify-center rounded-full p-0 font-mono text-[10px] font-normal leading-none shadow-none"
                aria-label={`${categoryDiagnosticCounts.error} errors`}
                title={`${categoryDiagnosticCounts.error} errors`}
              >
                {categoryDiagnosticCounts.error}
              </Badge>
            ) : null}
            {node.count !== undefined ? (
              <span
                className={`font-mono text-[10px] ${inert && !node.dimmed ? 'text-muted-foreground/70' : 'text-muted-foreground'}`}
              >
                {node.count}
              </span>
            ) : null}
          </span>
        ) : null}
      </button>
    </div>
  );
});

function ProjectSourceContextMenu({
  state,
  onClose,
  openOperation,
}: {
  state: SourceContextMenuState | null;
  onClose: () => void;
  openOperation: (state: SourceOperationDialogState) => void;
}) {
  if (!state) return null;
  const { node } = state;
  const root = node.path.split('/')[0];
  const sourceRoot = root === 'scripts' || root === 'shaders';
  const structural = sourceRoot && node.path !== root;
  const itemClass =
    'flex w-full items-center gap-2 rounded px-2 py-1.5 text-left text-xs hover:bg-accent disabled:opacity-50';
  return (
    <div
      className="fixed z-50 min-w-44 rounded-md border bg-popover p-1 text-popover-foreground shadow-lg"
      style={{ left: state.x, top: state.y }}
      onClick={(event) => event.stopPropagation()}
    >
      {node.kind === 'folder' && sourceRoot ? (
        <>
          <button
            className={itemClass}
            onClick={() => {
              openOperation({
                action: 'create-file',
                node,
                fileKind: root === 'scripts' ? 'lua' : 'shader',
              });
              onClose();
            }}
          >
            <FilePlus2 className="h-3.5 w-3.5" />
            New {root === 'scripts' ? 'Lua' : 'Shader'} File
          </button>
          <button
            className={itemClass}
            onClick={() => {
              openOperation({ action: 'create-folder', node });
              onClose();
            }}
          >
            <FolderOpen className="h-3.5 w-3.5" /> New Folder
          </button>
        </>
      ) : null}
      {structural ? (
        <>
          <div className="my-1 h-px bg-border" />
          <button
            className={itemClass}
            onClick={() => {
              openOperation({ action: 'rename', node });
              onClose();
            }}
          >
            <FileCode className="h-3.5 w-3.5" /> Rename
          </button>
          <button
            className={itemClass}
            onClick={() => {
              openOperation({ action: 'move', node });
              onClose();
            }}
          >
            <FolderOpen className="h-3.5 w-3.5" /> Move…
          </button>
          <button
            className={`${itemClass} text-destructive`}
            onClick={() => {
              openOperation({ action: 'delete', node });
              onClose();
            }}
          >
            <Trash2 className="h-3.5 w-3.5" /> Delete
          </button>
        </>
      ) : null}
      {!sourceRoot ? (
        <div className="px-2 py-1.5 text-xs text-muted-foreground">
          This source is structurally owned and cannot be moved from Files.
        </div>
      ) : null}
    </div>
  );
}

function ProjectSourceOperationDialog({
  state,
  onClose,
}: {
  state: SourceOperationDialogState | null;
  onClose: () => void;
}) {
  const mutate = useProjectSourceStore((store) => store.mutate);
  const findUsages = useProjectSourceStore((store) => store.usages);
  const [value, setValue] = useState('');
  const [usages, setUsages] = useState<readonly ProjectSourceUsage[]>([]);
  const [busy, setBusy] = useState(false);
  const [error, setError] = useState<string | null>(null);

  useEffect(() => {
    setError(null);
    setUsages([]);
    if (!state) return;
    const parent = state.node.path.split('/').slice(0, -1).join('/');
    if (state.action === 'create-file') {
      const extension = state.fileKind === 'lua' ? '.lua' : '.sc';
      setValue(`${state.node.path}/new-source${extension}`);
    } else if (state.action === 'create-folder') setValue(`${state.node.path}/new-folder`);
    else if (state.action === 'rename') setValue(state.node.label);
    else if (state.action === 'move') setValue(state.node.path);
    else setValue(parent);
    if (state.action === 'delete')
      void findUsages(state.node.path)
        .then(setUsages)
        .catch((cause) => {
          setError(cause instanceof Error ? cause.message : String(cause));
        });
  }, [findUsages, state]);

  if (!state) return null;
  const activeState = state;

  async function submit() {
    setBusy(true);
    setError(null);
    try {
      const parent = activeState.node.path.split('/').slice(0, -1).join('/');
      const operation =
        activeState.action === 'create-file'
          ? ({
              kind: 'create-file',
              path: value.trim(),
              fileKind: activeState.fileKind!,
            } as const)
          : activeState.action === 'create-folder'
            ? ({ kind: 'create-folder', path: value.trim() } as const)
            : activeState.action === 'rename'
              ? ({
                  kind: 'move',
                  fromPath: activeState.node.path,
                  toPath: parent ? `${parent}/${value.trim()}` : value.trim(),
                } as const)
              : activeState.action === 'move'
                ? ({ kind: 'move', fromPath: activeState.node.path, toPath: value.trim() } as const)
                : ({ kind: 'delete', path: activeState.node.path } as const);
      const result = await mutate(operation);
      if (!result.success) {
        setUsages(result.usages ?? usages);
        setError(result.error ?? 'Source operation failed.');
        return;
      }
      onClose();
    } finally {
      setBusy(false);
    }
  }

  const title =
    state.action === 'create-file'
      ? `New ${state.fileKind === 'lua' ? 'Lua' : 'Shader'} File`
      : state.action === 'create-folder'
        ? 'New Folder'
        : state.action === 'rename'
          ? `Rename ${state.node.label}`
          : state.action === 'move'
            ? `Move ${state.node.label}`
            : `Delete ${state.node.label}`;

  return (
    <Dialog open onOpenChange={(open) => !open && onClose()}>
      <DialogPopup>
        <DialogTitle>{title}</DialogTitle>
        <DialogDescription>
          {state.action === 'delete'
            ? 'Referenced source cannot be deleted. Review usages below before confirming.'
            : 'Source operations are committed as one Project workspace transaction.'}
        </DialogDescription>
        <div className="space-y-3">
          {state.action !== 'delete' ? (
            <Input
              aria-label="Source path"
              value={value}
              onChange={(event) => setValue(event.currentTarget.value)}
            />
          ) : null}
          {usages.length > 0 ? (
            <div className="max-h-40 space-y-1 overflow-auto rounded border p-2 text-xs">
              {usages.map((usage, index) => (
                <div key={`${usage.owner}:${usage.path}:${index}`}>
                  <span className="font-mono">{usage.owner}</span>: {usage.detail}
                </div>
              ))}
            </div>
          ) : null}
          {error ? <div className="text-xs text-destructive">{error}</div> : null}
          <div className="flex justify-end gap-2">
            <Button size="sm" variant="ghost" onClick={onClose}>
              Cancel
            </Button>
            <Button
              size="sm"
              variant={state.action === 'delete' ? 'destructive' : 'default'}
              disabled={busy || (state.action === 'delete' && usages.length > 0)}
              onClick={() => void submit()}
            >
              {state.action === 'delete' ? 'Delete' : 'Apply'}
            </Button>
          </div>
        </div>
      </DialogPopup>
    </Dialog>
  );
}

const ProjectFilesItem = memo(function ProjectFilesItemView({
  node,
  depth = 0,
  onContextMenu,
}: {
  node: ProjectFilesNode;
  depth?: number;
  onContextMenu: (state: SourceContextMenuState) => void;
}) {
  const expandedNodeIds = useProjectExplorerStore((state) => state.expandedNodeIds);
  const followExpandedNodeIds = useProjectExplorerStore((state) => state.followExpandedNodeIds);
  const activeNodeId = useProjectExplorerStore((state) => state.activeNodeId);
  const setActiveNodeId = useProjectExplorerStore((state) => state.setActiveNodeId);
  const toggleExpanded = useProjectExplorerStore((state) => state.toggleExpanded);
  const suppressFollowNodeId = useProjectExplorerStore((state) => state.suppressFollowNodeId);
  const openTab = useWorkbenchStore((state) => state.openTab);
  const manuallyExpanded = expandedNodeIds.includes(node.id);
  const followExpanded = followExpandedNodeIds.includes(node.id);
  const expanded = manuallyExpanded || followExpanded;
  const canExpand = node.kind === 'folder' && Boolean(node.children?.length);
  const Icon = node.kind === 'folder' ? FolderOpen : FileCode;

  function openNode() {
    setActiveNodeId(node.id);
    if (node.kind === 'folder') {
      if (!canExpand) return;
      if (expanded) suppressFollowNodeId(node.id);
      if (!followExpanded || manuallyExpanded) toggleExpanded(node.id);
      return;
    }
    if (!node.source) return;
    if (node.source.text) {
      openTab(buildProjectSourceTab(node.source));
      return;
    }
    const assetId = node.source.assetIds?.[0];
    if (!assetId) return;
    const tab = buildDefaultRecordTab({
      id: `assets:${assetId}`,
      label: assetId,
      type: 'asset',
      collection: 'assets',
      entityId: assetId,
    });
    if (tab)
      openTab({
        ...tab,
        resource: tab.resource ? { ...tab.resource, explorerNodeId: node.id } : tab.resource,
      });
  }

  return (
    <div>
      <button
        type="button"
        data-explorer-node-id={node.id}
        aria-expanded={canExpand ? expanded : undefined}
        className={`flex h-7 w-full min-w-0 items-center gap-1 rounded-sm px-2 py-1 text-left text-sm transition-colors hover:bg-accent ${
          activeNodeId === node.id ? 'bg-accent text-accent-foreground' : ''
        }`}
        style={{ paddingLeft: `${8 + depth * 14}px` }}
        onClick={openNode}
        onContextMenu={(event) => {
          event.preventDefault();
          onContextMenu({ node, x: event.clientX, y: event.clientY });
        }}
      >
        {canExpand ? (
          expanded ? (
            <ChevronDown className="h-3.5 w-3.5 shrink-0 text-muted-foreground" />
          ) : (
            <ChevronRight className="h-3.5 w-3.5 shrink-0 text-muted-foreground" />
          )
        ) : (
          <span className="w-3.5 shrink-0" />
        )}
        <Icon className="h-3.5 w-3.5 shrink-0 text-muted-foreground" />
        <span className="truncate">{node.label}</span>
      </button>
    </div>
  );
});

export function ProjectExplorer() {
  const projectDocument = useProjectStore((state) => state.document);
  const projectFilePath = useProjectStore((state) => state.projectFilePath);
  const projectSessionId = useProjectStore((state) => state.projectSessionId);
  const lastMutationPublication = useProjectStore((state) => state.lastMutationPublication);
  const project = isAuthoringProjectView(projectDocument) ? projectDocument : null;
  const admittedProject = useProjectStore((state) => state.admittedProject);
  // The tree consumes labels, membership and editor metadata, not Stage poses.
  // Reuse its presentation input only across an observed, contiguous transform
  // publication; all commands and menus still consume the current document.
  const treeInput = useRef({ admitted: admittedProject, project });
  const previousTreeInput = treeInput.current;
  if (
    admittedProject &&
    project &&
    previousTreeInput.project &&
    project.editor === previousTreeInput.project.editor &&
    (admittedProject === previousTreeInput.admitted ||
      (lastMutationPublication?.previousProject === previousTreeInput.admitted &&
        lastMutationPublication.project === admittedProject &&
        lastMutationPublication.changeSet.affectedPaths.length > 0 &&
        lastMutationPublication.changeSet.affectedPaths.every((pointer) =>
          /^\/stages\/[^/]+\/data\/nodes\/\d+(?:\/children\/\d+)*\/transform(?:\/|$)/.test(pointer),
        )))
  ) {
    treeInput.current = { admitted: admittedProject, project: previousTreeInput.project };
  } else {
    treeInput.current = { admitted: admittedProject, project };
  }
  const treeProject = treeInput.current.project;
  const nativeWorkingRevision = useCommandStore((state) => state.nativeWorkingRevision);
  const graphSnapshot = useCurrentAuthoringDependencyGraphSnapshot();
  const expandedNodeIds = useProjectExplorerStore((state) => state.expandedNodeIds);
  const followExpandedNodeIds = useProjectExplorerStore((state) => state.followExpandedNodeIds);
  const hiddenCollectionKeys = useProjectExplorerStore((state) => state.hiddenCollectionKeys);
  const followActiveTab = useProjectExplorerStore((state) => state.followActiveTab);
  const organizeByChapter = useProjectExplorerStore((state) => state.organizeByChapter);
  const groupUnassignedItems = useProjectExplorerStore((state) => state.groupUnassignedItems);
  const hideEmptyCategories = useProjectExplorerStore((state) => state.hideEmptyCategories);
  const showInfoOnHover = useProjectExplorerStore((state) => state.showInfoOnHover);
  const searchQuery = useProjectExplorerStore((state) => state.searchQuery);
  const filterTags = useProjectExplorerStore((state) => state.filterTags);
  const showTagFilter = useProjectExplorerStore((state) => state.showTagFilter);
  const exactMatch = useProjectExplorerStore((state) => state.exactMatch);
  const navigationMode = useProjectExplorerStore((state) => state.navigationMode);
  const setNavigationMode = useProjectExplorerStore((state) => state.setNavigationMode);
  const chapters = useProjectExplorerStore((state) => state.chapters);
  const hydrateExplorer = useProjectExplorerStore((state) => state.hydrate);
  const setSearchQuery = useProjectExplorerStore((state) => state.setSearchQuery);
  const setFilterTags = useProjectExplorerStore((state) => state.setFilterTags);
  const setShowTagFilter = useProjectExplorerStore((state) => state.setShowTagFilter);
  const setExactMatch = useProjectExplorerStore((state) => state.setExactMatch);
  const activeNodeId = useProjectExplorerStore((state) => state.activeNodeId);
  const setActiveNodeId = useProjectExplorerStore((state) => state.setActiveNodeId);
  const followSuppressedNodeIds = useProjectExplorerStore((state) => state.followSuppressedNodeIds);
  const setFollowExpandedNodeIds = useProjectExplorerStore(
    (state) => state.setFollowExpandedNodeIds,
  );
  const clearFollowSuppressedNodeIds = useProjectExplorerStore(
    (state) => state.clearFollowSuppressedNodeIds,
  );
  const sourceFiles = useProjectSourceStore((state) => state.files);
  const sourceFolders = useProjectSourceStore((state) => state.folders);
  const sourceTextById = useProjectSourceStore((state) => state.textById);
  const refreshProjectSources = useProjectSourceStore((state) => state.refresh);
  const clearProjectSources = useProjectSourceStore((state) => state.clear);
  const activeGroupId = useWorkbenchStore((state) => state.activeGroupId);
  const groupsById = useWorkbenchStore((state) => state.groupsById);
  const tabsById = useWorkbenchStore((state) => state.tabsById);
  const treeScrollRef = useRef<HTMLDivElement | null>(null);
  const [dialogState, setDialogState] = useState<EntityDialogState | null>(null);
  const [newEntityWizard, setNewEntityWizard] = useState<NewEntityWizardState | null>(null);
  const [alert, setAlert] = useState<ExplorerAlert | null>(null);
  const [contextMenu, setContextMenu] = useState<ContextMenuState | null>(null);
  const [sourceContextMenu, setSourceContextMenu] = useState<SourceContextMenuState | null>(null);
  const [sourceOperation, setSourceOperation] = useState<SourceOperationDialogState | null>(null);
  const [hoverDetails, setHoverDetails] = useState<HoverDetailsState | null>(null);
  const lastProjectKey = useRef<string | null>(null);
  const restoredSourceRecoverySessionId = useRef<string | null>(null);
  const lastFollowedActiveTabId = useRef<string | null>(null);
  const observedInitialActiveTab = useRef(false);

  const hoverDetailsX = useCallback(() => {
    return treeScrollRef.current?.getBoundingClientRect().right ?? null;
  }, []);
  const onHoverDetails = useCallback(
    (details: HoverDetailsState | null) => {
      if (showInfoOnHover) setHoverDetails(details);
    },
    [showInfoOnHover],
  );

  useEffect(() => {
    const projectKey = project ? (projectFilePath ?? project.project.id) : null;
    if (projectKey === lastProjectKey.current) return;
    lastProjectKey.current = projectKey;
    if (!project) {
      hydrateExplorer(undefined, undefined);
      return;
    }
    const editorState = editorProjectStateFromProject(project);
    hydrateExplorer(editorState.explorer, editorState.chapters);
  }, [hydrateExplorer, project, projectFilePath]);

  useEffect(() => {
    let active = true;
    if (!projectSessionId) {
      restoredSourceRecoverySessionId.current = null;
      clearProjectSources();
      return () => {
        active = false;
      };
    }
    void refreshProjectSources(projectSessionId).then((loaded) => {
      if (!loaded || !active || restoredSourceRecoverySessionId.current === projectSessionId)
        return;
      const currentProjectState = useProjectStore.getState();
      if (
        currentProjectState.projectSessionId !== projectSessionId ||
        useProjectSourceStore.getState().projectSessionId !== projectSessionId ||
        !currentProjectState.document
      )
        return;
      const editorState = editorProjectStateFromProject(currentProjectState.document);
      useProjectSourceStore.getState().restoreRecovery(editorState.sourceRecoveryById);
      restoredSourceRecoverySessionId.current = projectSessionId;
    });
    return () => {
      active = false;
    };
  }, [clearProjectSources, projectSessionId, refreshProjectSources]);

  // Source inventory is independent of the semantic Project tree. The native
  // structural writer acknowledges its own file additions/removals, so the
  // physical watcher need not emit an external delta for a completed Save.
  // Refresh on structural publications and when Files becomes visible.
  useEffect(() => {
    if (
      !projectSessionId ||
      !lastMutationPublication ||
      lastMutationPublication.changeSet.kind === 'load'
    )
      return;
    const changedRecordMembership = lastMutationPublication.changeSet.affectedPaths.some((path) => {
      const segments = path.split('/');
      return (
        segments.length === 3 &&
        Object.hasOwn(authoringCollectionMetadata, segments[1]) &&
        Boolean(segments[2])
      );
    });
    if (
      changedRecordMembership &&
      useProjectSourceStore.getState().projectSessionId === projectSessionId
    )
      void useProjectSourceStore.getState().reconcileExternal(projectSessionId);
  }, [lastMutationPublication, projectSessionId]);

  useEffect(() => {
    if (
      navigationMode !== 'files' ||
      !projectSessionId ||
      useProjectSourceStore.getState().projectSessionId !== projectSessionId
    )
      return;
    void useProjectSourceStore.getState().reconcileExternal(projectSessionId);
  }, [navigationMode, projectSessionId]);

  const explorer = useMemo(
    () => ({
      expandedNodeIds,
      hiddenCollectionKeys,
      followActiveTab,
      organizeByChapter,
      groupUnassignedItems,
      hideEmptyCategories,
      showInfoOnHover,
      searchQuery,
      filterTags,
      showTagFilter,
      exactMatch,
      navigationMode,
    }),
    [
      expandedNodeIds,
      exactMatch,
      filterTags,
      followActiveTab,
      groupUnassignedItems,
      hiddenCollectionKeys,
      hideEmptyCategories,
      navigationMode,
      organizeByChapter,
      searchQuery,
      showInfoOnHover,
      showTagFilter,
    ],
  );
  const activeFilterTags = useMemo(
    () => (showTagFilter ? filterTags : []),
    [filterTags, showTagFilter],
  );
  const isFiltering = Boolean(searchQuery.trim()) || activeFilterTags.length > 0;
  const workspaceSnapshot = useMemo(
    () =>
      isFiltering && navigationMode === 'project' && project && graphSnapshot
        ? buildNativeProjectSearchIndex(project, graphSnapshot)
        : null,
    [isFiltering, navigationMode, project, graphSnapshot],
  );
  const searchResponse = useMemo(() => {
    if (!workspaceSnapshot || !isFiltering) return null;
    if (nativeWorkingRevision !== null && (!graphSnapshot || !project)) return null;
    return searchProjectIndex(workspaceSnapshot, {
      text: searchQuery,
      tags: activeFilterTags,
      tagMode: 'all',
      tokenMode: 'all',
      threshold: exactMatch ? 0 : undefined,
      sort: { kind: 'label' },
    });
  }, [
    activeFilterTags,
    exactMatch,
    graphSnapshot,
    isFiltering,
    nativeWorkingRevision,
    project,
    searchQuery,
    workspaceSnapshot,
  ]);
  const visibleRecordKeys = useMemo(() => {
    if (!searchResponse) return null;
    return new Set(
      searchResponse.results.flatMap((result) =>
        result.document.collection && result.document.entityId
          ? [recordTargetKey(result.document.collection, result.document.entityId)]
          : [],
      ),
    );
  }, [searchResponse]);
  const tagSuggestions = useMemo(
    () => (showTagFilter && treeProject ? collectProjectTags(treeProject, filterTags) : []),
    [filterTags, showTagFilter, treeProject],
  );
  const tree = useMemo(
    () =>
      treeProject
        ? buildProjectExplorerTree(treeProject, { explorer, chapters, visibleRecordKeys })
        : [],
    [chapters, explorer, treeProject, visibleRecordKeys],
  );
  const filteredSourceFiles = useMemo(
    () => filterProjectFiles(sourceFiles, sourceTextById, searchQuery, exactMatch),
    [exactMatch, searchQuery, sourceFiles, sourceTextById],
  );
  const filesTree = useMemo(
    () => buildProjectFilesTree(filteredSourceFiles, searchQuery.trim() ? [] : sourceFolders),
    [filteredSourceFiles, searchQuery, sourceFolders],
  );
  const projectRows = useMemo(
    () => visibleExplorerRows(tree, expandedNodeIds, followExpandedNodeIds),
    [tree, expandedNodeIds, followExpandedNodeIds],
  );
  const fileRows = useMemo(
    () => visibleExplorerRows(filesTree, expandedNodeIds, followExpandedNodeIds),
    [filesTree, expandedNodeIds, followExpandedNodeIds],
  );
  const rows = navigationMode === 'project' ? projectRows : fileRows;
  const rowIndex = useMemo(() => new Map(rows.map(({ node }, index) => [node.id, index])), [rows]);
  const getItemKey = useCallback((index: number) => rows[index]!.node.id, [rows]);
  const virtualizer = useVirtualizer({
    count: rows.length,
    getScrollElement: () => treeScrollRef.current,
    getItemKey,
    estimateSize: () => 28,
    overscan: 8,
    // Electron supports scrollend; avoid the fallback debounce retaining
    // a notification after the scroll element has been unmounted.
    useScrollendEvent: true,
    initialRect: { width: 256, height: 550 },
  });
  const activeRowIndex = activeNodeId ? rowIndex.get(activeNodeId) : undefined;
  const activeTabId = groupsById[activeGroupId]?.activeTabId ?? null;
  const activeTab = useMemo(
    () => (activeTabId ? (tabsById[activeTabId] ?? null) : null),
    [activeTabId, tabsById],
  );

  useEffect(() => {
    clearFollowSuppressedNodeIds();
  }, [activeTabId, clearFollowSuppressedNodeIds]);

  useEffect(() => {
    if (!observedInitialActiveTab.current) {
      observedInitialActiveTab.current = true;
      lastFollowedActiveTabId.current = activeTabId;
      return;
    }
    if (activeTabId === lastFollowedActiveTabId.current) return;
    lastFollowedActiveTabId.current = activeTabId;
    if (!activeTab) return;
    if (activeTab.resource?.kind === 'source') {
      setNavigationMode('files');
      return;
    }
    if (activeTab.resource?.kind === 'record' && activeTab.resource.collection === 'assets') {
      setNavigationMode('files');
      return;
    }
    if (activeTab.resource?.kind === 'record' || activeTab.resource?.kind === 'project')
      setNavigationMode('project');
  }, [activeTab, activeTabId, setNavigationMode]);

  useEffect(() => {
    if (navigationMode !== 'project' || !followActiveTab || !activeTab) {
      setFollowExpandedNodeIds([]);
      return;
    }
    const placement = findProjectExplorerPlacementForTab(tree, activeTab);
    if (!placement) {
      setActiveNodeId(null);
      setFollowExpandedNodeIds([]);
      return;
    }
    setActiveNodeId(placement.node.id);
    setFollowExpandedNodeIds(
      placement.ancestorIds.filter(
        (nodeId) => !expandedNodeIds.includes(nodeId) && !followSuppressedNodeIds.includes(nodeId),
      ),
    );
  }, [
    activeTab,
    expandedNodeIds,
    followActiveTab,
    followSuppressedNodeIds,
    navigationMode,
    setActiveNodeId,
    setFollowExpandedNodeIds,
    tree,
  ]);

  useEffect(() => {
    if (navigationMode !== 'files' || !followActiveTab || !activeTab) return;
    const source =
      activeTab.resource?.kind === 'source' && activeTab.resource.sourceId
        ? (sourceFiles.find((candidate) => candidate.id === activeTab.resource?.sourceId) ?? null)
        : activeTab.resource?.kind === 'record' &&
            activeTab.resource.collection === 'assets' &&
            activeTab.resource.entityId
          ? findProjectSourceByAssetId(sourceFiles, activeTab.resource.entityId)
          : null;
    if (!source) {
      setActiveNodeId(null);
      setFollowExpandedNodeIds([]);
      return;
    }
    const placement = projectFilesPlacementForSource(filesTree, source.id);
    if (!placement) {
      setActiveNodeId(null);
      setFollowExpandedNodeIds([]);
      return;
    }
    setActiveNodeId(placement.node.id);
    setFollowExpandedNodeIds(
      placement.ancestorIds.filter(
        (nodeId) => !expandedNodeIds.includes(nodeId) && !followSuppressedNodeIds.includes(nodeId),
      ),
    );
  }, [
    activeTab,
    expandedNodeIds,
    filesTree,
    followActiveTab,
    followSuppressedNodeIds,
    navigationMode,
    setActiveNodeId,
    setFollowExpandedNodeIds,
    sourceFiles,
  ]);

  useEffect(() => {
    if (!followActiveTab || activeRowIndex === undefined) return;
    const frame = window.requestAnimationFrame(() => {
      virtualizer.scrollToIndex(activeRowIndex, { align: 'auto' });
    });
    return () => window.cancelAnimationFrame(frame);
  }, [activeNodeId, activeRowIndex, followActiveTab, navigationMode, virtualizer]);

  useEffect(() => {
    if (!project) return;
    function openWizard(event: Event) {
      const detail = (event as CustomEvent<WorkspaceToolbarCommandDetail>).detail;
      const command = typeof detail === 'string' ? detail : detail?.command;
      if (event.type === 'noveltea-open-new-entity-wizard') setNewEntityWizard({});
      if (command === 'new-entity') setNewEntityWizard({});
    }
    window.addEventListener(WORKSPACE_TOOLBAR_COMMAND_EVENT, openWizard);
    window.addEventListener('noveltea-open-new-entity-wizard', openWizard);
    return () => {
      window.removeEventListener(WORKSPACE_TOOLBAR_COMMAND_EVENT, openWizard);
      window.removeEventListener('noveltea-open-new-entity-wizard', openWizard);
    };
  }, [project]);

  if (!project) {
    return (
      <div className="flex h-full min-h-0 flex-col">
        <div className="space-y-1 border-b p-2">
          <Button
            className="h-8 w-full justify-start gap-2 px-2"
            size="default"
            variant="ghost"
            onClick={() => dispatchWorkspaceToolbarCommand('new-project')}
          >
            <FilePlus2 className="h-3.5 w-3.5" />
            New Project
          </Button>
          <Button
            className="h-8 w-full justify-start gap-2 px-2"
            size="default"
            variant="ghost"
            onClick={() => dispatchWorkspaceToolbarCommand('open-project')}
          >
            <FolderOpen className="h-3.5 w-3.5" />
            Open Project
          </Button>
        </div>
        <div className="min-h-0 flex-1 overflow-y-auto p-2">
          <RecentProjectsList compact noBorder />
        </div>
      </div>
    );
  }

  return (
    <div className="flex h-full min-h-0 flex-col">
      <ProjectHeading projectName={project.project.name.trim() || 'Project'} />
      <div className="border-b">
        <SearchInput
          value={searchQuery}
          onValueChange={setSearchQuery}
          placeholder={navigationMode === 'project' ? 'Search project' : 'Search files'}
          aria-label={navigationMode === 'project' ? 'Search project' : 'Search files'}
          clearAriaLabel={
            navigationMode === 'project' ? 'Clear project search' : 'Clear file search'
          }
          inputClassName="h-8 rounded-none border-0 border-b bg-transparent pr-24 text-xs focus-visible:ring-0"
          endActions={
            <>
              <button
                type="button"
                className={`flex size-6 items-center justify-center rounded-sm text-muted-foreground hover:bg-accent hover:text-accent-foreground ${exactMatch ? 'bg-accent text-accent-foreground' : ''}`}
                aria-pressed={exactMatch}
                aria-label="Toggle exact match"
                title="Exact match"
                onClick={() => setExactMatch(!exactMatch)}
              >
                <WholeWord className="size-3.5" />
              </button>
              {navigationMode === 'project' ? (
                <button
                  type="button"
                  className={`flex size-6 items-center justify-center rounded-sm text-muted-foreground hover:bg-accent hover:text-accent-foreground ${showTagFilter ? 'bg-accent text-accent-foreground' : ''}`}
                  aria-pressed={showTagFilter}
                  aria-label="Toggle tag filter"
                  title="Toggle tag filter"
                  onClick={() => setShowTagFilter(!showTagFilter)}
                >
                  <Tags className="size-3.5" />
                </button>
              ) : null}
            </>
          }
        />
        {navigationMode === 'project' && showTagFilter ? (
          <TagInput
            className="text-xs [&>div:first-child]:min-h-8 [&>div:first-child]:rounded-none [&>div:first-child]:border-0 [&>div:first-child]:bg-transparent [&>div:first-child]:py-0 [&>div:first-child]:pl-2 [&>div:first-child]:pr-8 [&>div:first-child]:focus-within:ring-0"
            value={filterTags}
            onChange={setFilterTags}
            suggestions={tagSuggestions}
            placeholder="Filter by tag"
            allowCreate={false}
          />
        ) : null}
        {navigationMode === 'project' && searchResponse?.diagnostics.length ? (
          <div className="text-xs text-destructive">{searchResponse.diagnostics[0]?.message}</div>
        ) : null}
      </div>
      <div
        ref={treeScrollRef}
        data-explorer-scroll-viewport
        className="min-h-0 flex-1 overflow-y-auto px-1"
        onScroll={() => setHoverDetails(null)}
      >
        <div className="relative w-full" style={{ height: virtualizer.getTotalSize() }}>
          {virtualizer.getVirtualItems().map((item) => (
            <div
              key={item.key}
              className="absolute top-0 left-0 w-full"
              style={{ transform: `translateY(${item.start}px)` }}
            >
              {navigationMode === 'project' ? (
                <ProjectExplorerItem
                  node={projectRows[item.index]!.node}
                  depth={projectRows[item.index]!.depth}
                  project={treeProject}
                  onContextMenu={setContextMenu}
                  onHoverDetails={onHoverDetails}
                  getHoverDetailsX={hoverDetailsX}
                />
              ) : (
                <ProjectFilesItem
                  node={fileRows[item.index]!.node}
                  depth={fileRows[item.index]!.depth}
                  onContextMenu={setSourceContextMenu}
                />
              )}
            </div>
          ))}
        </div>
        {navigationMode === 'project' && tree.length === 0 && isFiltering ? (
          <div className="p-3 text-xs text-muted-foreground">
            No project records match the current search.
          </div>
        ) : null}
        {navigationMode === 'files' && filesTree.length === 0 ? (
          <div className="p-3 text-xs text-muted-foreground">
            {searchQuery.trim() ? 'No files match the current search.' : 'No author-managed files.'}
          </div>
        ) : null}
      </div>
      <div className="grid shrink-0 grid-cols-2 border-t p-1">
        <Button
          size="sm"
          variant={navigationMode === 'project' ? 'secondary' : 'ghost'}
          className="h-7 rounded-r-none"
          onClick={() => setNavigationMode('project')}
        >
          Project
        </Button>
        <Button
          size="sm"
          variant={navigationMode === 'files' ? 'secondary' : 'ghost'}
          className="h-7 rounded-l-none"
          onClick={() => setNavigationMode('files')}
        >
          Files
        </Button>
      </div>
      {navigationMode === 'project' && showInfoOnHover ? (
        <ProjectExplorerHoverDetails state={hoverDetails} project={project} />
      ) : null}
      <ProjectSourceContextMenu
        state={navigationMode === 'files' ? sourceContextMenu : null}
        onClose={() => setSourceContextMenu(null)}
        openOperation={setSourceOperation}
      />
      <ProjectSourceOperationDialog
        state={sourceOperation}
        onClose={() => setSourceOperation(null)}
      />
      <ExplorerContextMenu
        state={navigationMode === 'project' ? contextMenu : null}
        project={project}
        onClose={() => setContextMenu(null)}
        openDialog={setDialogState}
        openCreateWizard={setNewEntityWizard}
        showAlert={setAlert}
      />
      <EntityOperationDialog
        state={dialogState}
        project={project}
        onClose={() => setDialogState(null)}
      />
      <NewEntityWizardDialog
        open={newEntityWizard !== null}
        project={project}
        initialCollection={newEntityWizard?.collection ?? null}
        onOpenChange={(open) => {
          if (!open) setNewEntityWizard(null);
        }}
      />
      <Dialog
        open={alert !== null}
        onOpenChange={(open) => {
          if (!open) setAlert(null);
        }}
      >
        <DialogPopup>
          <DialogTitle>{alert?.title ?? 'Project explorer warning'}</DialogTitle>
          <DialogDescription>{alert?.message}</DialogDescription>
          <div className="flex justify-end">
            <Button size="sm" onClick={() => setAlert(null)}>
              OK
            </Button>
          </div>
        </DialogPopup>
      </Dialog>
    </div>
  );
}
