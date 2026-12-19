import { getHotkeyManager } from '@tanstack/hotkeys';
import { EDITOR_HOTKEY_METADATA, type EditorHotkeyId } from '../../shared/editor-hotkeys';
import { cameraPreviewVisibilityKey } from '../../shared/camera-preview-preferences';
import { projectForEditor as authoringProjectForEditor } from '@/project/project-for-editor';
import { useProjectStore } from '@/project/project-store';
import { useWorkbenchStore } from '@/workbench/workbench-store';
import { useWorkspaceStore } from '@/stores/workspace-store';
import { useBottomPanelStore } from '@/workbench/bottom-panel-store';
import { usePreferencesStore } from '@/stores/preferences-store';
import { useHotspotFocusStore } from '@/components/hotspots/hotspot-focus-store';
import { toggleTabPreview } from '@/workbench/preview-visibility-command';
import { dispatchWorkspaceToolbarCommand } from '@/workspace/workspace-toolbar-events';

function dispatchHotspotHistory(action: 'undo' | 'redo') {
  const workbench = useWorkbenchStore.getState();
  const tabId = workbench.groupsById[workbench.activeGroupId]?.activeTabId;
  const focus = useHotspotFocusStore.getState();
  if (!tabId || !focus.sessionsByTabId[tabId]) return false;
  focus[action](tabId);
  return true;
}

const NON_TEXT_INPUT_TYPES = new Set([
  'checkbox',
  'radio',
  'range',
  'color',
  'button',
  'submit',
  'reset',
  'file',
  'image',
]);

function isEditableTextTarget(target: Element | null): boolean {
  if (!target) return false;
  if (target instanceof HTMLElement && target.isContentEditable) return true;
  if (
    target.closest(
      '.cm-editor, [contenteditable="true"], [contenteditable=""], [contenteditable="plaintext-only"], [role="textbox"], [role="searchbox"]',
    )
  ) {
    return true;
  }
  const control = target.closest('input, textarea, select');
  if (!control) return false;
  if (control instanceof HTMLTextAreaElement) return !control.readOnly;
  if (control instanceof HTMLSelectElement) return true;
  if (control instanceof HTMLInputElement) {
    return !control.readOnly && !NON_TEXT_INPUT_TYPES.has((control.type || 'text').toLowerCase());
  }
  return false;
}

const handledEvents = new WeakSet<KeyboardEvent>();

export function dispatchEditorHotkey(command: EditorHotkeyId, event?: KeyboardEvent) {
  const metadata = EDITOR_HOTKEY_METADATA[command];
  if (
    metadata.owner !== 'renderer' ||
    event?.isComposing ||
    (event?.repeat && !metadata.allowRepeat) ||
    (event && (event.defaultPrevented || handledEvents.has(event)))
  )
    return false;
  // Query TanStack's authoritative exclusive scope instead of DOM dialog roles so
  // non-modal Base UI Popovers (which also carry role="dialog") do not block shortcuts.
  if (getHotkeyManager().scopes.state.exclusive !== null) return false;
  const target = event?.target instanceof Element ? event.target : document.activeElement;
  if (target?.closest('[data-terminal-panel]') && !metadata.terminalAllowed) return false;
  const pane = target?.closest('[data-workbench-editor-pane]');
  const workbench = useWorkbenchStore.getState();
  if (
    pane &&
    (pane.hasAttribute('inert') ||
      pane.getAttribute('data-hidden') === 'true' ||
      pane.getAttribute('aria-hidden') === 'true' ||
      pane.getAttribute('data-workbench-group-id') !== workbench.activeGroupId)
  )
    return false;
  if (metadata.ignoreInputs && isEditableTextTarget(target)) return false;
  if (event) handledEvents.add(event);
  event?.preventDefault();
  event?.stopPropagation();
  switch (command) {
    case 'file.new':
      dispatchWorkspaceToolbarCommand(
        authoringProjectForEditor(useProjectStore.getState().document)
          ? 'new-entity'
          : 'new-project',
      );
      break;
    case 'file.open':
      dispatchWorkspaceToolbarCommand('open-project');
      break;
    case 'file.save':
      dispatchWorkspaceToolbarCommand('save');
      break;
    case 'file.saveAll':
      dispatchWorkspaceToolbarCommand('save-all');
      break;
    case 'file.saveAs':
      dispatchWorkspaceToolbarCommand('save-as');
      break;
    case 'workbench.closeActiveTab':
      dispatchWorkspaceToolbarCommand('close-active-tab');
      break;
    case 'workbench.reopenClosedTab':
      dispatchWorkspaceToolbarCommand('reopen-closed-tab');
      break;
    case 'view.commandPalette':
      dispatchWorkspaceToolbarCommand('command-palette');
      break;
    case 'view.toggleBottomPanel':
      dispatchWorkspaceToolbarCommand('toggle-bottom-panel');
      break;
    case 'view.toggleTerminal': {
      const panel = useBottomPanelStore.getState();
      if (panel.visible && panel.activePanelId === 'terminal') panel.setVisible(false);
      else {
        panel.setActivePanelId('terminal');
        panel.setVisible(true);
      }
      break;
    }
    case 'view.togglePreview': {
      const workbench = useWorkbenchStore.getState();
      const tabId = workbench.groupsById[workbench.activeGroupId]?.activeTabId;
      const activeTab = tabId ? workbench.tabsById[tabId] : undefined;
      if (activeTab) toggleTabPreview(activeTab);
      break;
    }
    case 'edit.undo':
      if (!dispatchHotspotHistory('undo')) dispatchWorkspaceToolbarCommand('undo');
      break;
    case 'edit.redo':
      if (!dispatchHotspotHistory('redo')) dispatchWorkspaceToolbarCommand('redo');
      break;
    case 'viewport.select':
    case 'viewport.move':
    case 'viewport.rotate':
    case 'viewport.scale':
    case 'viewport.orientation':
    case 'viewport.pivot':
    case 'viewport.frame':
    case 'viewport.cancel': {
      const workbench = useWorkbenchStore.getState();
      const tabId = workbench.groupsById[workbench.activeGroupId]?.activeTabId;
      if (tabId && workbench.tabsById[tabId]?.editorType === 'stage-detail') {
        window.dispatchEvent(
          new CustomEvent('noveltea:stage-tool', {
            detail: { tabId, tool: command.slice('viewport.'.length) },
          }),
        );
      }
      break;
    }
    case 'viewport.toggleCameraPreview': {
      const workbench = useWorkbenchStore.getState();
      const tabId = workbench.groupsById[workbench.activeGroupId]?.activeTabId;
      const activeTab = tabId ? workbench.tabsById[tabId] : undefined;
      const currentProject = authoringProjectForEditor(useProjectStore.getState().document);
      const stageSpace =
        activeTab?.resource?.collection === 'stages' && activeTab.resource.entityId
          ? currentProject?.stages?.[activeTab.resource.entityId]?.data.space
          : undefined;
      const visibility = cameraPreviewVisibilityKey(stageSpace);
      const prefs = usePreferencesStore.getState();
      prefs.setCameraPreview({ [visibility]: !prefs.cameraPreview[visibility] });
      break;
    }
    case 'view.toggleSidebar': {
      const workspace = useWorkspaceStore.getState();
      workspace.setSidebarExpanded(!workspace.sidebarExpanded);
      break;
    }
    case 'window.toggleFullscreen':
    case 'window.toggleDevTools':
    case 'window.zoomIn':
    case 'window.zoomOut':
    case 'window.resetZoom':
      break;
  }

  return true;
}
