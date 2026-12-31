import { projectEdits } from '@/commands/project-editing';
import {
  discardNativeField,
  flushNativeField,
  useNativeFieldDraftStore,
  unresolvedNativeFieldOwners,
  discardRecoveredNativeFieldsForOwner,
} from '@/commands/native-field-drafts';
import { useEffect, useMemo, useState } from 'react';
import { useTranslation } from 'react-i18next';
import { Button } from '@/components/ui/button';
import { Dialog, DialogDescription, DialogPopup, DialogTitle } from '@/components/ui/dialog';
import { flushStructuralCommandPersistence, useCommandStore } from '@/commands/command-store';
import { useProjectStore } from '@/project/project-store';
import { useProjectSourceStore } from '@/project/project-source-store';
import { useCandidateRepairStore } from '@/project/candidate-repair-store';
import { useWorkspaceStore } from '@/stores/workspace-store';
import { hasRemainingViewForSaveUnit, useCloseGuardStore } from './close-guard-store';
import {
  runDraftActions,
  selectDraftDirtyByTabId,
  selectDraftEntriesForTab,
  useDraftDirtyStore,
} from './draft-dirty-store';
import {
  getTabDirtyState,
  restorePathPatchesFromSaved,
  restoreSaveUnitPatchesFromSaved,
} from './dirty-state';
import { projectNativeExternalResult } from '@/project/native-external-projection';
import { MUTATION_SURFACE_ATTRIBUTIONS } from '@/project/save-unit-registry';
import { saveActiveSaveUnit } from '@/project/project-save-coordinator';
import {
  buildCurrentEditorRecoveryState,
  currentTabRecoveryDirtySaveUnitIds,
  buildEditorProjectStateSnapshot,
  discardLoadedRecoverySaveUnits,
  editorProjectStateFromProject,
  mergeEditorProjectState,
  setLoadedEditorProjectState,
} from './project-editor-state';
import { buildJsonPointer, type JsonPointer } from '@/project/json-pointer';
import { useWorkbenchStore } from './workbench-store';
import { speechSaveUnitsClosing, tabCloseRequiresDirtyPrompt } from './close-guard-store';
import { selectPendingSaveUnitIds, usePendingInputStore } from './pending-input-store';

export function DirtyCloseDialog() {
  const { t } = useTranslation('workspace');
  const [saving, setSaving] = useState(false);
  const [actionError, setActionError] = useState<string | null>(null);
  const pendingClose = useCloseGuardStore((state) => state.pendingClose);
  useEffect(() => setActionError(null), [pendingClose]);
  const clearPendingClose = useCloseGuardStore((state) => state.clearPendingClose);
  const confirmPendingClose = useCloseGuardStore((state) => state.confirmPendingClose);
  const tabsById = useWorkbenchStore((state) => state.tabsById);
  const project = useProjectStore((state) => state.document);
  const savedDocument = useProjectStore((state) => state.savedDocument);
  const nativeDirtyIndex = useProjectStore((state) => state.nativeDirtyIndex);
  const setProjectSaving = useProjectStore((state) => state.setSaving);
  const setProjectSaveError = useProjectStore((state) => state.setSaveError);
  const setDiagnostics = useWorkspaceStore((state) => state.setDiagnostics);
  const setStatusMessage = useWorkspaceStore((state) => state.setStatusMessage);
  const addTimelineEntry = useWorkspaceStore((state) => state.addTimelineEntry);
  const executeCommand = projectEdits.execute;
  const draftEntries = useDraftDirtyStore((state) => state.entriesByKey);
  const pendingInputEntries = usePendingInputStore((state) => state.entriesBySaveUnitId);
  const pendingSaveUnitIds = useMemo(
    () => selectPendingSaveUnitIds({ entriesBySaveUnitId: pendingInputEntries }),
    [pendingInputEntries],
  );
  const recoveryDirtySaveUnitIds = pendingClose
    ? currentTabRecoveryDirtySaveUnitIds()
    : new Set<string>();
  const unresolvedFieldSaveUnitIds = unresolvedNativeFieldOwners().saveUnitIds;
  const clearDraftDirtyForTab = useDraftDirtyStore((state) => state.clearDraftDirtyForTab);
  const pendingTabs = useMemo(
    () =>
      pendingClose
        ? pendingClose.tabIds
            .map((tabId) => tabsById[tabId])
            .filter((tab): tab is NonNullable<typeof tab> => Boolean(tab))
        : [],
    [pendingClose, tabsById],
  );
  const pendingDirtyStates = pendingTabs.map((pendingTab) => ({
    tab: pendingTab,
    dirty: getTabDirtyState(
      pendingTab,
      project,
      savedDocument,
      selectDraftDirtyByTabId({ entriesByKey: draftEntries }),
      pendingSaveUnitIds,
      recoveryDirtySaveUnitIds,
      unresolvedFieldSaveUnitIds,
      nativeDirtyIndex,
    ),
  }));
  const requestedTabIds = useMemo(
    () => new Set(pendingClose?.tabIds ?? []),
    [pendingClose?.tabIds],
  );
  const dirtyTabStates = pendingDirtyStates.filter((entry) =>
    tabCloseRequiresDirtyPrompt(entry.tab.id, requestedTabIds),
  );
  const speechSaveUnitIds = pendingClose ? speechSaveUnitsClosing(requestedTabIds) : [];
  const draftOnlyTabIds = new Set(
    dirtyTabStates
      .filter(
        ({ dirty }) =>
          dirty.draftDirty &&
          !!dirty.saveUnitId &&
          hasRemainingViewForSaveUnit(dirty.saveUnitId, requestedTabIds),
      )
      .map(({ tab: dirtyTab }) => dirtyTab.id),
  );
  const tab = pendingTabs[0] ?? null;
  const primaryDirtyTab = dirtyTabStates[0]?.tab ?? tab;
  const dirtyCount = dirtyTabStates.length;
  const closeCount = pendingClose?.tabIds.length ?? 0;

  const closeApprovedTabs = () => {
    if (!pendingClose) return;
    confirmPendingClose();
  };
  const reportFailure = (message: string) => {
    setActionError(message);
    setStatusMessage(message);
  };

  const saveAndClose = async () => {
    if (!pendingClose || pendingTabs.length === 0) return;
    setActionError(null);
    setSaving(true);
    setProjectSaving(true);
    try {
      for (const { tab: dirtyTab } of dirtyTabStates) {
        if (dirtyTab.editorType !== 'candidate-repair') continue;
        const id = dirtyTab.resource?.sourceId;
        if (!id || !(await useCandidateRepairStore.getState().save(id))) {
          reportFailure(t('candidateRepair.saveFailed'));
          return;
        }
        useWorkbenchStore.getState().setTabDirty(dirtyTab.id, false);
      }
      await flushStructuralCommandPersistence();
      for (const { tab: dirtyTab, dirty: dirtyState } of dirtyTabStates) {
        if (dirtyState.draftDirty) {
          const applied = await runDraftActions(
            selectDraftEntriesForTab(
              { entriesByKey: useDraftDirtyStore.getState().entriesByKey },
              dirtyTab.id,
            ),
            'apply',
          );
          if (!applied) {
            const message = t('dirtyClose.applyDraftBeforeSave');
            setProjectSaveError(message);
            reportFailure(message);
            return;
          }
        }
      }
      const saveUnitIds = [
        ...new Set(
          dirtyTabStates
            .filter(({ tab: dirtyTab }) => !draftOnlyTabIds.has(dirtyTab.id))
            .map(({ dirty }) => (dirty.dirty ? dirty.saveUnitId : null))
            .filter((saveUnitId): saveUnitId is string => Boolean(saveUnitId))
            .concat(speechSaveUnitIds),
        ),
      ];
      for (const saveUnitId of saveUnitIds) {
        const result = await saveActiveSaveUnit(saveUnitId);
        if (!result.success && result.status !== 'nothing-to-save') {
          const message =
            result.diagnostics.find((diagnostic) => diagnostic.severity === 'error')?.message ??
            result.response?.error ??
            result.diagnostics[0]?.message ??
            t('dirtyClose.saveFailed');
          setProjectSaveError(message);
          reportFailure(message);
          setDiagnostics(result.diagnostics);
          addTimelineEntry({ source: 'command', message, detail: result });
          return;
        }
        if (result.remainingDirtySaveUnitIds.includes(saveUnitId)) {
          const message = t('dirtyClose.changedDuringSave');
          setProjectSaveError(message);
          reportFailure(message);
          addTimelineEntry({ source: 'command', message, detail: result });
          return;
        }
      }
      const message =
        saveUnitIds.length === 0
          ? t('dirtyClose.appliedDraft')
          : t('dirtyClose.savedItems', { count: saveUnitIds.length });
      setStatusMessage(message);
      addTimelineEntry({ source: 'command', message, detail: { saveUnitIds } });
      closeApprovedTabs();
    } catch (error) {
      const message = error instanceof Error ? error.message : t('dirtyClose.saveFailed');
      setProjectSaveError(message);
      reportFailure(message);
      addTimelineEntry({ source: 'command', message, detail: error });
    } finally {
      setSaving(false);
      setProjectSaving(false);
    }
  };

  const discardAndClose = async () => {
    if (!pendingClose || pendingTabs.length === 0 || saving) return;
    setActionError(null);
    setSaving(true);
    try {
      for (const { tab: dirtyTab } of dirtyTabStates) {
        if (dirtyTab.editorType !== 'candidate-repair') continue;
        const id = dirtyTab.resource?.sourceId;
        const entry = id ? useCandidateRepairStore.getState().entries[id] : undefined;
        if (id && entry?.source) {
          useCandidateRepairStore.getState().setBuffer(id, entry.source.text);
          useWorkbenchStore.getState().setTabDirty(dirtyTab.id, false);
        }
      }
      const restoredSaveUnitIds = new Set<string>();
      const ownerIds = new Set(
        dirtyTabStates
          .filter(({ tab: dirtyTab }) => !draftOnlyTabIds.has(dirtyTab.id))
          .map(({ dirty }) => dirty.saveUnitId)
          .filter((id): id is string => Boolean(id)),
      );
      // The restore patches must be calculated *after* any already dispatched
      // native edits publish. Otherwise a field pending at dialog-open time can
      // land after the discard and silently recreate the discarded change.
      const activeProject = useProjectStore.getState();
      for (const [fieldKey, field] of Object.entries(useNativeFieldDraftStore.getState().entries)) {
        if (
          !ownerIds.has(field.saveUnitId) ||
          field.projectSessionId !== activeProject.projectSessionId ||
          field.projectInstanceId !== activeProject.projectInstanceId
        )
          continue;
        if (!(await flushNativeField(fieldKey)) && !(await discardNativeField(fieldKey))) {
          reportFailure(t('projectField.discardPending'));
          return;
        }
      }
      const latest = useProjectStore.getState();
      const latestRecovery = buildCurrentEditorRecoveryState();
      const patches = dirtyTabStates.flatMap(({ tab: dirtyTab, dirty }) => {
        if (draftOnlyTabIds.has(dirtyTab.id) || !dirty.dirty) return [];
        if (dirty.saveUnitId && restoredSaveUnitIds.has(dirty.saveUnitId)) return [];
        if (dirty.saveUnitId) restoredSaveUnitIds.add(dirty.saveUnitId);
        const recoveryPaths = dirty.saveUnitId
          ? (latestRecovery.saveUnitsById[dirty.saveUnitId]?.affectedPaths as
              | JsonPointer[]
              | undefined)
          : undefined;
        return restoreSaveUnitPatchesFromSaved(
          dirtyTab,
          latest.document,
          latest.savedDocument,
          recoveryPaths ?? [],
        );
      });
      for (const saveUnitId of speechSaveUnitIds) {
        restoredSaveUnitIds.add(saveUnitId);
        patches.push(
          ...restorePathPatchesFromSaved(
            buildJsonPointer(['speech', saveUnitId.slice('speech:'.length)]),
            latest.document!,
            latest.savedDocument,
          ),
        );
      }
      const discardUsingNativeDisk = async (): Promise<boolean> => {
        for (const saveUnitId of restoredSaveUnitIds) {
          const result = await useCommandStore.getState().useNativeDiskUnitAsync(
            saveUnitId,
            (acknowledged) => {
              const state = useProjectStore.getState();
              if (!state.document || !state.savedDocument)
                throw new Error('Cannot discard without an admitted native Project.');
              const previous = buildEditorProjectStateSnapshot();
              const projected = projectNativeExternalResult({
                saved: state.savedDocument,
                working: state.document,
                recovery: previous.recovery,
                result: acknowledged,
              });
              const tracked = editorProjectStateFromProject(projected.working);
              const savedTracked = editorProjectStateFromProject(projected.saved);
              const workingEditorState = {
                ...previous,
                chapters: tracked.chapters,
                tags: tracked.tags,
                recordMetadata: tracked.recordMetadata,
                recovery: projected.recovery,
              };
              const savedEditorState = {
                ...previous,
                chapters: savedTracked.chapters,
                tags: savedTracked.tags,
                recordMetadata: savedTracked.recordMetadata,
                recovery: projected.recovery,
              };
              if (
                !useProjectStore.getState().publishExternalReconciliation({
                  document: mergeEditorProjectState(projected.working, workingEditorState),
                  savedDocument: mergeEditorProjectState(projected.saved, savedEditorState),
                  scriptSourcePaths: state.scriptSourcePaths,
                  nativeDirtyOwnerPaths: acknowledged.dirtyOwnerPaths,
                  affectedPaths: [
                    ...projected.affectedPaths,
                    ...patches.map((patch) => patch.path),
                  ],
                })
              )
                throw new Error('Native Discard could not publish the authoritative Project.');
              setLoadedEditorProjectState(workingEditorState);
            },
            'discard',
          );
          if (!result.ok) {
            reportFailure(result.diagnostics[0]?.message ?? t('dirtyClose.discardFailed'));
            return false;
          }
        }
        return true;
      };
      if (
        patches.length > 0 &&
        useCommandStore.getState().nativeWorkingRevision !== null &&
        useCommandStore.getState().nativeMutationFailure !== null
      ) {
        // Recover from a native command lock without creating another editor
        // mutation. A healthy command path instead preserves cross-owner logical
        // discard semantics and its undo history.
        if (!(await discardUsingNativeDisk())) return;
      } else if (patches.length > 0) {
        const result = await executeCommand({
          type: 'project.applyPatch',
          ...MUTATION_SURFACE_ATTRIBUTIONS.discardDirtyUnits,
          label:
            dirtyTabStates.length === 1 && primaryDirtyTab
              ? t('dirtyClose.discardNamed', { title: primaryDirtyTab.title })
              : t('dirtyClose.discardTabs', { count: dirtyTabStates.length }),
          payload: patches,
        });
        if (!result.ok) {
          // A rejected Save can leave a native Project with work that the
          // renderer cannot re-apply safely. Don't Save must still be able to
          // discard exactly the selected logical unit through native authority.
          if (
            useCommandStore.getState().nativeWorkingRevision !== null &&
            (await discardUsingNativeDisk())
          ) {
            // Native owner acknowledged the discard; proceed with tab-local
            // draft and recovery cleanup below.
          } else {
            reportFailure(
              result.diagnostics.find((diagnostic) => diagnostic.severity === 'error')?.message ??
                t('dirtyClose.discardFailed'),
            );
            return;
          }
        }
      }
      for (const owner of ownerIds) {
        if (!discardRecoveredNativeFieldsForOwner(owner)) {
          reportFailure(t('projectField.discardPending'));
          return;
        }
      }
      for (const { tab: dirtyTab, dirty: dirtyState } of dirtyTabStates) {
        if (!dirtyState.draftDirty) continue;
        const discarded = await runDraftActions(
          selectDraftEntriesForTab(
            { entriesByKey: useDraftDirtyStore.getState().entriesByKey },
            dirtyTab.id,
          ),
          'discard',
        );
        if (!discarded) {
          reportFailure(t('dirtyClose.discardDraftFailed'));
          return;
        }
        clearDraftDirtyForTab(dirtyTab.id);
      }
      for (const { tab: dirtyTab } of dirtyTabStates) {
        if (dirtyTab.resource?.kind === 'source' && dirtyTab.resource.sourceId) {
          if (!(await useProjectSourceStore.getState().discard(dirtyTab.resource.sourceId))) {
            reportFailure(useProjectSourceStore.getState().error ?? t('dirtyClose.discardFailed'));
            return;
          }
        }
      }
      discardLoadedRecoverySaveUnits(restoredSaveUnitIds);
      closeApprovedTabs();
    } catch (error) {
      reportFailure(error instanceof Error ? error.message : t('dirtyClose.discardFailed'));
    } finally {
      setSaving(false);
    }
  };

  const hasPersistentDirty =
    speechSaveUnitIds.length > 0 ||
    dirtyTabStates.some((entry) => entry.dirty.persistentDirty || entry.dirty.pendingInputDirty);
  const hasDraftDirty = dirtyTabStates.some((entry) => entry.dirty.draftDirty);
  const onlyTabLocalDraftResolution =
    dirtyTabStates.length > 0 &&
    dirtyTabStates.every(({ tab: dirtyTab }) => draftOnlyTabIds.has(dirtyTab.id));
  const title =
    closeCount > 1
      ? t('dirtyClose.titleTabs', { count: closeCount })
      : primaryDirtyTab
        ? t('dirtyClose.titleNamed', { title: primaryDirtyTab.title })
        : t('dirtyClose.titleModified');
  const description =
    closeCount > 1
      ? draftOnlyTabIds.size > 0
        ? t('dirtyClose.multipleWithSharedDraft', {
            count: dirtyCount,
            dirtyCount,
            closeCount,
          })
        : t('dirtyClose.multiple', { count: dirtyCount, dirtyCount, closeCount })
      : onlyTabLocalDraftResolution
        ? t('dirtyClose.localDraftOnly')
        : hasDraftDirty
          ? t('dirtyClose.draftAndProject')
          : t('dirtyClose.projectOnly');

  return (
    <Dialog
      open={pendingClose !== null}
      onOpenChange={(open) => {
        if (!open) clearPendingClose();
      }}
    >
      <DialogPopup>
        <DialogTitle>{title}</DialogTitle>
        <DialogDescription>{description}</DialogDescription>
        {actionError && (
          <p role="alert" className="mt-3 text-sm text-destructive">
            {actionError}
          </p>
        )}
        <div className="mt-4 flex flex-wrap justify-end gap-2">
          <Button size="sm" variant="ghost" onClick={clearPendingClose} disabled={saving}>
            {t('dirtyClose.cancel')}
          </Button>
          <Button
            size="sm"
            variant="destructive"
            onClick={discardAndClose}
            disabled={pendingTabs.length === 0 || saving}
          >
            {t('dirtyClose.dontSave')}
          </Button>
          <Button
            size="sm"
            onClick={() => void saveAndClose()}
            disabled={pendingTabs.length === 0 || saving || (!hasPersistentDirty && !hasDraftDirty)}
          >
            {saving
              ? t('dirtyClose.saving')
              : onlyTabLocalDraftResolution
                ? t('dirtyClose.apply')
                : t('dirtyClose.save')}
          </Button>
        </div>
      </DialogPopup>
    </Dialog>
  );
}
