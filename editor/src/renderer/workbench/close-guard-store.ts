import { create } from 'zustand';
import {
  cancelSpeculativeGesture,
  flushSpeculativeGestures,
  hasReleasedSpeculativeGestures,
} from '@/commands/speculative-gesture';
import {
  useDraftDirtyStore,
  selectDraftDirtyByTabId,
  selectDraftEntriesForTab,
} from './draft-dirty-store';
import {
  NATIVE_FIELD_DRAFT_SCHEMA,
  unresolvedNativeFieldOwners,
} from '@/commands/native-field-drafts';
import { getTabDirtyState } from './dirty-state';
import { useProjectStore } from '@/project/project-store';
import {
  configurationTabShowsDirty,
  useConfigurationAutosaveStatus,
} from '@/project/project-configuration-autosave';
import { useWorkbenchStore } from './workbench-store';
import { resolveSaveUnitForTab, speechSaveUnitsForTab } from '@/project/save-unit-registry';
import { jsonValuesEqual, type JsonValue } from '@/project/json-value';
import type { WorkbenchTab } from './workbench-types';
import { selectPendingSaveUnitIds, usePendingInputStore } from './pending-input-store';
import { currentTabRecoveryDirtySaveUnitIds } from './project-editor-state';

export type CloseTabsReason = 'close' | 'close-all' | 'close-others' | 'close-right';

export interface PendingCloseTabs {
  groupId: string;
  tabIds: string[];
  reason: CloseTabsReason;
}

interface CloseGuardStoreState {
  pendingClose: PendingCloseTabs | null;
  requestCloseTabs: (groupId: string, tabIds: string[], reason: CloseTabsReason) => void;
  requestCloseTab: (groupId: string, tabId: string) => void;
  requestCloseOtherTabs: (groupId: string, tabId: string) => void;
  requestCloseTabsToRight: (groupId: string, tabId: string) => void;
  requestCloseAllTabsInGroup: (groupId: string) => void;
  confirmPendingClose: () => void;
  clearPendingClose: () => void;
}

function orderedRequestedTabIds(groupTabIds: string[], tabIds: string[]): string[] {
  const requested = new Set(tabIds);
  return groupTabIds.filter((tabId) => requested.has(tabId));
}

export function hasRemainingViewForSaveUnit(
  saveUnitId: string,
  requestedTabIds: ReadonlySet<string>,
): boolean {
  const workbench = useWorkbenchStore.getState();
  const project = useProjectStore.getState().document;
  return Object.values(workbench.tabsById).some((candidate) => {
    if (requestedTabIds.has(candidate.id)) return false;
    const resolution = resolveSaveUnitForTab(candidate, project);
    return resolution.status === 'savable' && resolution.descriptor.id === saveUnitId;
  });
}

/** Unsaved timing whose last view is among the closing tabs. */
export function speechSaveUnitsClosing(requestedTabIds: ReadonlySet<string>): string[] {
  const { tabsById } = useWorkbenchStore.getState();
  const { document, savedDocument } = useProjectStore.getState();
  const units = (tab: WorkbenchTab) => speechSaveUnitsForTab(tab, [document, savedDocument]);
  const read = (value: JsonValue | null, unit: string) =>
    (value as { speech?: Record<string, JsonValue> } | null)?.speech?.[
      unit.slice('speech:'.length)
    ];
  const remaining = new Set(
    Object.values(tabsById).flatMap((tab) => (requestedTabIds.has(tab.id) ? [] : units(tab))),
  );
  return [
    ...new Set([...requestedTabIds].flatMap((id) => (tabsById[id] ? units(tabsById[id]!) : []))),
  ].filter((unit) => {
    if (remaining.has(unit)) return false;
    const current = read(document, unit);
    const saved = read(savedDocument, unit);
    return current === undefined || saved === undefined
      ? current !== saved
      : !jsonValuesEqual(current, saved);
  });
}

export function tabCloseRequiresDirtyPrompt(
  tabId: string,
  requestedTabIds: ReadonlySet<string>,
): boolean {
  const workbench = useWorkbenchStore.getState();
  const tab = workbench.tabsById[tabId];
  if (!tab) return false;
  const project = useProjectStore.getState();
  if (
    speechSaveUnitsForTab(tab, [project.document, project.savedDocument]).some((unit) =>
      speechSaveUnitsClosing(requestedTabIds).includes(unit),
    )
  )
    return true;
  const draftStore = useDraftDirtyStore.getState();
  const draftDirtyByTabId = selectDraftDirtyByTabId(draftStore);
  // Ordinary tab-local drafts need an explicit resolution even when a sibling
  // view remains. Shared Project field intents instead belong to the owner:
  // only closing its final view requires a prompt.
  if (
    selectDraftEntriesForTab(draftStore, tabId).some(
      (entry) => entry.dirty && entry.schema !== NATIVE_FIELD_DRAFT_SCHEMA,
    )
  )
    return true;
  const pendingSaveUnitIds = selectPendingSaveUnitIds(usePendingInputStore.getState());
  const recoveryDirtySaveUnitIds = currentTabRecoveryDirtySaveUnitIds();
  const dirty = getTabDirtyState(
    tab,
    project.document,
    project.savedDocument,
    draftDirtyByTabId,
    pendingSaveUnitIds,
    recoveryDirtySaveUnitIds,
    unresolvedNativeFieldOwners().saveUnitIds,
    project.nativeDirtyIndex,
  );
  // Autosaved configuration remains recoverable after its tab is closed:
  // native field intents and the project-level autosave controller outlive
  // their views. Invalid raw input, failures, recovered or blocked units
  // still require explicit resolution on the final view.
  if (
    !dirty.pendingInputDirty &&
    !configurationTabShowsDirty(
      dirty,
      useConfigurationAutosaveStatus.getState(),
      project.projectInstanceId,
    )
  )
    return false;
  return !dirty.saveUnitId || !hasRemainingViewForSaveUnit(dirty.saveUnitId, requestedTabIds);
}

const pendingCloseFlushes = new Set<string>();

export const useCloseGuardStore = create<CloseGuardStoreState>()((set, get) => ({
  pendingClose: null,
  requestCloseTabs: (groupId, tabIds, reason) => {
    const workbench = useWorkbenchStore.getState();
    const group = workbench.groupsById[groupId];
    if (!group) return;
    const requestedTabIds = orderedRequestedTabIds(group.tabIds, tabIds).filter(
      (tabId) => !!workbench.tabsById[tabId],
    );
    if (requestedTabIds.length === 0) return;
    const projectInstanceId = useProjectStore.getState().projectInstanceId;
    const flushKey = JSON.stringify([projectInstanceId, groupId, [...requestedTabIds].sort()]);
    if (pendingCloseFlushes.has(flushKey)) return;
    const owners = new Set<string>();
    for (const id of requestedTabIds) {
      const resolution = resolveSaveUnitForTab(
        workbench.tabsById[id]!,
        useProjectStore.getState().document,
      );
      if (resolution.status === 'savable') owners.add(resolution.descriptor.id);
    }
    cancelSpeculativeGesture();
    if (hasReleasedSpeculativeGestures(owners)) {
      pendingCloseFlushes.add(flushKey);
      void flushSpeculativeGestures(owners).then(
        () => {
          pendingCloseFlushes.delete(flushKey);
          if (useProjectStore.getState().projectInstanceId === projectInstanceId)
            get().requestCloseTabs(groupId, requestedTabIds, reason);
        },
        () => {
          // A failed barrier must not close the tab or leave a stuck request.
          pendingCloseFlushes.delete(flushKey);
        },
      );
      return;
    }
    const requested = new Set(requestedTabIds);
    const hasDirtyTab = requestedTabIds.some((tabId) =>
      tabCloseRequiresDirtyPrompt(tabId, requested),
    );
    if (!hasDirtyTab) {
      workbench.closeTabs(groupId, requestedTabIds);
      return;
    }
    set({ pendingClose: { groupId, tabIds: requestedTabIds, reason } });
  },
  requestCloseTab: (groupId, tabId) => get().requestCloseTabs(groupId, [tabId], 'close'),
  requestCloseOtherTabs: (groupId, tabId) => {
    const group = useWorkbenchStore.getState().groupsById[groupId];
    if (!group || !group.tabIds.includes(tabId)) return;
    get().requestCloseTabs(
      groupId,
      group.tabIds.filter((candidateId) => candidateId !== tabId),
      'close-others',
    );
  },
  requestCloseTabsToRight: (groupId, tabId) => {
    const group = useWorkbenchStore.getState().groupsById[groupId];
    if (!group) return;
    const index = group.tabIds.indexOf(tabId);
    if (index < 0) return;
    get().requestCloseTabs(groupId, group.tabIds.slice(index + 1), 'close-right');
  },
  requestCloseAllTabsInGroup: (groupId) => {
    const group = useWorkbenchStore.getState().groupsById[groupId];
    if (!group) return;
    get().requestCloseTabs(groupId, group.tabIds, 'close-all');
  },
  confirmPendingClose: () => {
    const pendingClose = get().pendingClose;
    if (!pendingClose) return;
    useWorkbenchStore.getState().closeTabs(pendingClose.groupId, pendingClose.tabIds);
    set({ pendingClose: null });
  },
  clearPendingClose: () => set({ pendingClose: null }),
}));
