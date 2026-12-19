import { useCallback, useEffect, useMemo, useRef, useState } from 'react';
import { useTranslation } from 'react-i18next';
import { useWorldViewportStyle } from './use-world-viewport-style';
import { EnginePreviewHost } from '@/components/engine-preview-host';
import { useEnginePreview } from '@/hooks/use-engine-preview';
import { usePreferencesStore } from '@/stores/preferences-store';
import { cameraPreviewVisibilityKey } from '../../shared/camera-preview-preferences';
import {
  effectiveViewportShortcutBindings,
  type PreviewToEditorMessage,
} from '../../shared/preview-protocol';
import { useOptionalWorkbenchEditorLocation } from '@/workbench/workbench-editor-location';
import { useWorkbenchStore } from '@/workbench/workbench-store';
import { useCommandHotkeyLabels, useHotkeyPlatform } from '@/hotkeys/use-command-hotkey-label';
import type { ViewportHotkeyId } from '../../shared/editor-hotkeys';
import {
  BuiltinViewportScene,
  type BuiltinViewportState,
  type BuiltinViewportSpace,
  type BuiltinViewportTool,
} from './builtin-viewport-scene';
import { StageViewportInputSurface } from './StageViewportInputSurface';
import { dispatchStageViewportEvent } from './stage-viewport-events';

const worldTools: BuiltinViewportTool[] = ['select', 'move', 'rotate', 'scale'];
const canvasTools: BuiltinViewportTool[] = [...worldTools, 'pivot'];
const TOOL_HOTKEY_IDS: Record<BuiltinViewportTool, ViewportHotkeyId> = {
  select: 'viewport.select',
  move: 'viewport.move',
  rotate: 'viewport.rotate',
  scale: 'viewport.scale',
  pivot: 'viewport.pivot',
};
const noop = () => {};

function withShortcutHint(label: string, shortcut: string | null): string {
  return shortcut ? `${label} (${shortcut})` : label;
}

/** Mount only while the owning category is open. Visibility suspends the
 * retained host; unmounting releases the iframe and its native context. */
export function BuiltinViewportPreview({
  space = 'world-3d',
  visible = true,
  showHitRegions = false,
  fadeHitRegions = false,
}: {
  space?: BuiltinViewportSpace;
  visible?: boolean;
  showHitRegions?: boolean;
  fadeHitRegions?: boolean;
}) {
  const { t } = useTranslation('settings');
  const tools = space === 'canvas-2d' ? canvasTools : worldTools;
  const sceneRef = useRef<BuiltinViewportScene | null>(null);
  const [state, setState] = useState<BuiltinViewportState | null>(null);
  const [error, setError] = useState<string | null>(null);
  const [readyGeneration, setReadyGeneration] = useState<string | null>(null);
  const [documentVisible, setDocumentVisible] = useState(!document.hidden);
  const location = useOptionalWorkbenchEditorLocation();
  const activeGroupId = useWorkbenchStore((state) => state.activeGroupId);
  const persistentActive =
    !location ||
    (location.isActiveInGroup && location.isVisible && activeGroupId === location.groupId);
  const persistentActiveRef = useRef(persistentActive);
  persistentActiveRef.current = persistentActive;
  const active = visible && documentVisible;
  const activeRef = useRef(active);
  activeRef.current = active;
  const hotkeyOverrides = usePreferencesStore((s) => s.hotkeys);
  const hotkeyPlatform = useHotkeyPlatform();
  const formatCommandHotkey = useCommandHotkeyLabels();
  const viewportShortcuts = useMemo(
    () => effectiveViewportShortcutBindings(hotkeyOverrides, hotkeyPlatform),
    [hotkeyOverrides, hotkeyPlatform],
  );
  const viewportShortcutsRef = useRef(viewportShortcuts);
  viewportShortcutsRef.current = viewportShortcuts;
  const showFpsCounter = usePreferencesStore((s) => s.showPreviewFpsCounter);
  const fpsCap = usePreferencesStore((s) => s.previewFpsCap);
  const rmluiRasterSnap = usePreferencesStore((s) => s.previewRmlUiRasterSnap);
  const onMessage = useCallback(
    (message: PreviewToEditorMessage) => {
      if (message.type === 'ready') {
        setReadyGeneration(`${message.hostGeneration}:${message.transportGeneration}`);
      } else if (
        message.type === 'stage-viewport-drag' ||
        message.type === 'stage-viewport-selection' ||
        message.type === 'stage-viewport-hover' ||
        message.type === 'stage-viewport-shortcut'
      ) {
        if (!persistentActiveRef.current || !activeRef.current) return false;
        const scene = sceneRef.current;
        if (!scene || message.routeId !== scene.routeId) return false;
        if (message.type === 'stage-viewport-shortcut' && message.tool === 'toggleCameraPreview') {
          if (!scene.handle(message)) return false;
          const prefs = usePreferencesStore.getState();
          const visibility = cameraPreviewVisibilityKey(space);
          prefs.setCameraPreview({ [visibility]: !prefs.cameraPreview[visibility] });
          return true;
        }
        const handled = scene.handle(message);
        return dispatchStageViewportEvent(scene.routeId, message) || handled;
      }
    },
    [space],
  );
  const controller = useEnginePreview({
    source: { kind: 'builtin', scene: 'viewport-demo' },
    embedded: true,
    shortcutFrameMode: 'interactive',
    timeoutMs: 15000,
    onReady: noop,
    onMessage,
    onError: setError,
  });
  const { loadSession } = controller;
  const sendStyle = useMemo(
    () => (readyGeneration && state?.ready ? controller.setStageViewportStyle : null),
    [controller, readyGeneration, state?.ready],
  );
  useWorldViewportStyle(sendStyle, showHitRegions, setError, readyGeneration, fadeHitRegions);
  useEffect(() => {
    let disposed = false;
    void loadSession().catch((e) => {
      if (!disposed) setError(e instanceof Error ? e.message : String(e));
    });
    return () => {
      disposed = true;
    };
  }, [loadSession]);
  useEffect(() => {
    const changed = () => setDocumentVisible(!document.hidden);
    document.addEventListener('visibilitychange', changed);
    return () => document.removeEventListener('visibilitychange', changed);
  }, []);
  useEffect(() => {
    if (!readyGeneration) return;
    setError(null);
    const scene = new BuiltinViewportScene(
      controller,
      setState,
      space,
      viewportShortcutsRef.current,
    );
    sceneRef.current = scene;
    setState(scene.snapshot());
    void scene.setVisible(activeRef.current);
    void scene.reset();
    return () => {
      scene.dispose();
      if (sceneRef.current === scene) sceneRef.current = null;
    };
  }, [controller, readyGeneration, space]);
  useEffect(() => {
    sceneRef.current?.setViewportShortcuts(viewportShortcuts);
  }, [viewportShortcuts]);
  useEffect(() => {
    void sceneRef.current?.setVisible(active);
  }, [active]);
  useEffect(() => {
    if (!readyGeneration) return;
    let disposed = false;
    void controller.setEngineSettings({ showFpsCounter, fpsCap, rmluiRasterSnap }).catch((e) => {
      if (!disposed) setError(e instanceof Error ? e.message : String(e));
    });
    return () => {
      disposed = true;
    };
  }, [controller, readyGeneration, showFpsCounter, fpsCap, rmluiRasterSnap]);
  const onShortcut = (tool: string) => {
    if (!persistentActive) return;
    if (tool === 'toggleCameraPreview') {
      const prefs = usePreferencesStore.getState();
      const visibility = cameraPreviewVisibilityKey(space);
      prefs.setCameraPreview({ [visibility]: !prefs.cameraPreview[visibility] });
    } else if (tool === 'orientation') sceneRef.current?.toggleOrientation();
    else if (tools.includes(tool as BuiltinViewportTool))
      sceneRef.current?.setTool(tool as BuiltinViewportTool);
  };
  const failure = error ?? state?.error;
  const orientationLabel = t(`viewport.tools.${state?.orientation ?? 'world'}`);
  const orientationShortcut = formatCommandHotkey('viewport.orientation');
  const cameraPreviewShortcut = formatCommandHotkey('viewport.toggleCameraPreview');
  const statusHintItems = [
    ...tools
      .map((tool) => {
        const shortcut = formatCommandHotkey(TOOL_HOTKEY_IDS[tool]);
        return shortcut ? { id: tool, shortcut, label: t(`viewport.tools.${tool}`) } : null;
      })
      .filter((item): item is { id: BuiltinViewportTool; shortcut: string; label: string } =>
        Boolean(item),
      ),
    ...(orientationShortcut
      ? [{ id: 'orientation', shortcut: orientationShortcut, label: orientationLabel }]
      : []),
    ...(cameraPreviewShortcut
      ? [
          {
            id: 'camera-preview',
            shortcut: cameraPreviewShortcut,
            label: t('viewport.cameraPreview'),
          },
        ]
      : []),
  ];
  return (
    <div data-builtin-viewport data-viewport-space={space} className="flex min-h-0 flex-col gap-1">
      <div className="flex flex-wrap gap-1 text-xs">
        {tools.map((tool) => {
          const toolLabel = t(`viewport.tools.${tool}`);
          const shortcut = formatCommandHotkey(TOOL_HOTKEY_IDS[tool]);
          return (
            <button
              type="button"
              key={tool}
              aria-pressed={state?.tool === tool}
              disabled={!state?.ready}
              title={withShortcutHint(toolLabel, shortcut)}
              onClick={() => sceneRef.current?.setTool(tool)}
              className="rounded px-2 py-1 capitalize aria-pressed:bg-accent"
            >
              {toolLabel}
            </button>
          );
        })}
        <button
          type="button"
          disabled={!state?.ready}
          title={withShortcutHint(orientationLabel, orientationShortcut)}
          onClick={() => sceneRef.current?.toggleOrientation()}
          className="rounded px-2 py-1 capitalize"
        >
          {orientationLabel}
        </button>
        {space === 'world-3d' && (
          <button
            type="button"
            disabled={!state?.ready}
            onClick={() =>
              void sceneRef.current?.reset(
                state?.projection === 'perspective-3d' ? 'orthographic-3d' : 'perspective-3d',
              )
            }
            className="rounded px-2 py-1"
          >
            {t(
              state?.projection === 'orthographic-3d'
                ? 'viewport.tools.orthographic'
                : 'viewport.tools.perspective',
            )}
          </button>
        )}
        <button
          type="button"
          disabled={!sceneRef.current}
          onClick={() => {
            setError(null);
            void sceneRef.current?.reset();
          }}
          className="rounded px-2 py-1"
        >
          {t('viewport.resetScene')}
        </button>
      </div>
      <div
        className="relative aspect-video min-h-0 overflow-hidden bg-zinc-950"
        data-builtin-viewport-ready={state?.ready && !failure ? 'true' : 'false'}
        data-builtin-viewport-revision={state?.revision ?? undefined}
      >
        <EnginePreviewHost
          {...controller}
          embedded
          connectionState={failure ? 'error' : state?.ready ? 'ready' : 'loading'}
          onActivateContainingGroup={noop}
          onConnecting={noop}
          onError={setError}
          showConnectionOverlay={false}
          className="absolute inset-0"
          iframeClassName="h-full w-full border-0"
        />
        {state?.ready && sceneRef.current && !failure && (
          <StageViewportInputSurface
            controller={controller}
            routeId={sceneRef.current.routeId}
            onToolShortcut={onShortcut}
            visible={active}
            shortcutsEnabled={persistentActive}
            activate={noop}
          />
        )}
        {(!state?.ready || failure || !active) && (
          <div
            role={failure ? 'alert' : 'status'}
            className="absolute inset-0 z-20 grid place-items-center bg-background text-xs text-muted-foreground"
          >
            {failure ?? (active ? t('viewport.loading') : '')}
          </div>
        )}
      </div>
      {statusHintItems.length > 0 && (
        <div
          data-slot="viewport-shortcut-hints"
          className="flex flex-wrap items-center gap-x-2.5 gap-y-1 text-[11px] text-muted-foreground"
        >
          {statusHintItems.map((item) => (
            <span key={item.id} className="inline-flex items-center gap-1">
              <kbd className="rounded border bg-muted px-1 py-0.5 font-mono text-[10px] leading-none text-foreground">
                {item.shortcut}
              </kbd>
              <span>{item.label}</span>
            </span>
          ))}
        </div>
      )}
    </div>
  );
}
