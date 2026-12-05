import { useLayoutEffect, useRef, type WheelEvent } from 'react';
import { useDroppable } from '@dnd-kit/core';
import { RotateCcw, SplitSquareHorizontal, SplitSquareVertical } from 'lucide-react';
import { Button } from '@/components/ui/button';
import { ContextMenu, ContextMenuTrigger } from '@/components/ui/context-menu';
import { diagnosticSeverityForRecord } from '@/diagnostics/project-diagnostic-severity';
import { defaultEditorRegistry } from './default-editors';
import { renderEditorToolbar } from './editor-registry';
import { useProjectStore } from '@/project/project-store';
import {
  configurationTabShowsDirty,
  useConfigurationAutosaveStatus,
} from '@/project/project-configuration-autosave';
import { useWorkspaceStore } from '@/stores/workspace-store';
import { useCloseGuardStore } from './close-guard-store';
import { selectDraftDirtyByTabId, useDraftDirtyStore } from './draft-dirty-store';
import { selectPendingSaveUnitIds, usePendingInputStore } from './pending-input-store';
import { getTabDirtyState } from './dirty-state';
import { currentTabRecoveryDirtySaveUnitIds } from './project-editor-state';
import { useWorkbenchStore } from './workbench-store';
import { WorkbenchTabContextMenu } from './WorkbenchTabContextMenu';
import { workbenchTabGroupDndId } from './WorkbenchTabDndContext';
import { WorkbenchTabItem } from './WorkbenchTabItem';
import type { WorkbenchGroup, WorkbenchTab } from './workbench-types';

interface WorkbenchTabsProps {
  group: WorkbenchGroup;
  tabs: WorkbenchTab[];
}

export function WorkbenchTabs({ group, tabs }: WorkbenchTabsProps) {
  const tabStripRef = useRef<HTMLDivElement | null>(null);
  const recentlyClosedTabs = useWorkbenchStore((state) => state.recentlyClosedTabs);
  const activateTab = useWorkbenchStore((state) => state.activateTab);
  const requestCloseTab = useCloseGuardStore((state) => state.requestCloseTab);
  const splitGroup = useWorkbenchStore((state) => state.splitGroup);
  const reopenLastClosedTab = useWorkbenchStore((state) => state.reopenLastClosedTab);
  const { setNodeRef: setDroppableNodeRef } = useDroppable({
    id: workbenchTabGroupDndId(group.id),
    data: { kind: 'workbench-tab-group', groupId: group.id },
  });
  const project = useProjectStore((state) => state.document);
  const savedDocument = useProjectStore((state) => state.savedDocument);
  const nativeDirtyIndex = useProjectStore((state) => state.nativeDirtyIndex);
  const projectInstanceId = useProjectStore((state) => state.projectInstanceId);
  const autosave = useConfigurationAutosaveStatus();
  const diagnostics = useWorkspaceStore((state) => state.diagnostics);
  const draftEntries = useDraftDirtyStore((state) => state.entriesByKey);
  const draftDirtyByTabId = selectDraftDirtyByTabId({ entriesByKey: draftEntries });
  const pendingInputEntries = usePendingInputStore((state) => state.entriesBySaveUnitId);
  const pendingSaveUnitIds = selectPendingSaveUnitIds({
    entriesBySaveUnitId: pendingInputEntries,
  });
  const recoveryDirtySaveUnitIds = currentTabRecoveryDirtySaveUnitIds();
  const activeTabId = group.activeTabId;
  const activeTab = activeTabId ? (tabs.find((tab) => tab.id === activeTabId) ?? null) : null;

  // Adjust only the tab strip so activating an overflowed tab cannot scroll ancestor containers.
  useLayoutEffect(() => {
    const strip = tabStripRef.current;
    if (!strip || !activeTabId) return;
    const activeTabElement = [
      ...strip.querySelectorAll<HTMLElement>('[data-workbench-tab-id]'),
    ].find((element) => element.dataset.workbenchTabId === activeTabId);
    if (!activeTabElement) return;

    const stripRect = strip.getBoundingClientRect();
    const tabRect = activeTabElement.getBoundingClientRect();
    if (tabRect.left < stripRect.left) {
      strip.scrollLeft -= stripRect.left - tabRect.left;
    } else if (tabRect.right > stripRect.right) {
      strip.scrollLeft += tabRect.right - stripRect.right;
    }
  }, [activeTabId, tabs.length]);

  const splitActive = (direction: 'horizontal' | 'vertical') => {
    splitGroup({
      sourceGroupId: group.id,
      direction,
      tabId: activeTab?.id,
      moveTab: false,
    });
  };

  const scrollTabs = (event: WheelEvent<HTMLDivElement>) => {
    if (event.ctrlKey || event.metaKey) return;

    const strip = event.currentTarget;
    const rawDelta = Math.abs(event.deltaX) > Math.abs(event.deltaY) ? event.deltaX : event.deltaY;
    if (rawDelta === 0) return;

    const scale = event.deltaMode === 1 ? 16 : event.deltaMode === 2 ? strip.clientWidth : 1;
    const delta = rawDelta * scale;
    const maxScrollLeft = strip.scrollWidth - strip.clientWidth;
    const nextScrollLeft = Math.max(0, Math.min(maxScrollLeft, strip.scrollLeft + delta));
    if (nextScrollLeft === strip.scrollLeft) return;

    event.preventDefault();
    strip.scrollLeft = nextScrollLeft;
  };

  return (
    <div className="flex h-8 shrink-0 items-stretch border-t bg-background">
      <div
        ref={(element) => {
          tabStripRef.current = element;
          setDroppableNodeRef(element);
        }}
        data-workbench-tab-strip-id={group.id}
        className="relative flex min-w-0 flex-1 self-stretch overflow-x-auto [scrollbar-width:none] [&::-webkit-scrollbar]:hidden"
        onWheel={scrollTabs}
      >
        {tabs.map((tab, index) => {
          const active = tab.id === activeTabId;
          const dirtyState = getTabDirtyState(
            tab,
            project,
            savedDocument,
            draftDirtyByTabId,
            pendingSaveUnitIds,
            recoveryDirtySaveUnitIds,
            undefined,
            nativeDirtyIndex,
          );
          const dirty = configurationTabShowsDirty(dirtyState, autosave, projectInstanceId);
          return (
            <ContextMenu key={tab.id}>
              <ContextMenuTrigger className="contents">
                <WorkbenchTabItem
                  groupId={group.id}
                  tab={tab}
                  active={active}
                  dirty={dirty}
                  diagnosticSeverity={diagnosticSeverityForRecord(
                    diagnostics,
                    tab.resource?.collection,
                    tab.resource?.entityId,
                  )}
                  index={index}
                  onActivate={() => activateTab(group.id, tab.id)}
                  onRequestClose={() => requestCloseTab(group.id, tab.id)}
                />
              </ContextMenuTrigger>
              <WorkbenchTabContextMenu group={group} tab={tab} />
            </ContextMenu>
          );
        })}
        <div className="min-w-3 flex-1 border-b" />
      </div>
      <div className="flex shrink-0 items-center gap-0 border-b px-1">
        {activeTab ? renderEditorToolbar(defaultEditorRegistry, activeTab) : null}
        {activeTab ? (
          <>
            <Button
              size="sm"
              variant="ghost"
              className="h-6 w-6 p-0"
              aria-label="Split right"
              onClick={() => splitActive('horizontal')}
            >
              <SplitSquareHorizontal className="h-3 w-3" />
            </Button>
            <Button
              size="sm"
              variant="ghost"
              className="h-6 w-6 p-0"
              aria-label="Split down"
              onClick={() => splitActive('vertical')}
            >
              <SplitSquareVertical className="h-3 w-3" />
            </Button>
          </>
        ) : null}
        {recentlyClosedTabs.length > 0 ? (
          <Button
            size="sm"
            variant="ghost"
            className="h-6 w-6 p-0"
            aria-label="Reopen closed tab"
            onClick={reopenLastClosedTab}
          >
            <RotateCcw className="h-3 w-3" />
          </Button>
        ) : null}
      </div>
    </div>
  );
}
