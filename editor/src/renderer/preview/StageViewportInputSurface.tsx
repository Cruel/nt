import { useTranslation } from 'react-i18next';
import { useCallback, useEffect, useRef, useSyncExternalStore } from 'react';
import type { EnginePreviewController } from '@/hooks/use-engine-preview';
import {
  CANVAS_DROP_MIME,
  isCanvasDropRecord,
  matchesStageViewportShortcutBinding,
  type StageViewportInput,
  type StageViewportCursor,
} from '../../shared/preview-protocol';
import { subscribeStageViewportEvents } from './stage-viewport-events';
import {
  cameraPreviewVisibilityKey,
  type CameraPreviewPlacement,
} from '../../shared/camera-preview-preferences';
import { usePreferencesStore } from '@/stores/preferences-store';
import { StageViewportReadoutBadge } from './StageViewportReadoutBadge';
import { VIEWPORT_HOTKEY_IDS, type ViewportHotkeyId } from '../../shared/editor-hotkeys';

// Never reuse an epoch across remounts of a retained iframe/lease.
let hoverSequence = 0;

type Input = StageViewportInput extends infer Message
  ? Message extends StageViewportInput
    ? Omit<Message, 'configurationId' | 'routeId'>
    : never
  : never;

/** Own document-level mouse gestures in the top-level editor, never in the OOP iframe.
 * Only normalized input crosses the existing preview port. */
export function StageViewportInputSurface({
  controller,
  routeId,
  ownerTabId,
  onToolShortcut,
  visible,
  shortcutsEnabled = true,
  activate,
}: {
  controller: EnginePreviewController;
  routeId: string;
  ownerTabId?: string;
  onToolShortcut?: (tool: string) => void;
  visible: boolean;
  shortcutsEnabled?: boolean;
  activate: () => void;
}) {
  const hoverResetRef = useRef<(() => void) | undefined>(undefined);
  const subscribeConfiguration = controller.subscribeStageInputConfiguration;
  const subscribe = useCallback(
    (listener: () => void) =>
      subscribeConfiguration(() => {
        hoverResetRef.current?.();
        listener();
      }),
    [subscribeConfiguration],
  );
  const { t } = useTranslation('workspace');
  const configuration = useSyncExternalStore(subscribe, controller.stageInputConfiguration);
  const ref = useRef<HTMLDivElement>(null);
  const activateRef = useRef(activate);
  activateRef.current = activate;
  const shortcutRef = useRef(onToolShortcut);
  shortcutRef.current = onToolShortcut;
  const shortcutsEnabledRef = useRef(shortcutsEnabled);
  shortcutsEnabledRef.current = shortcutsEnabled;
  const sendStageInput = controller.sendStageInput;
  const sendCameraPreview = controller.setStageCameraPreview;
  const subscribeCameraPreferences = controller.subscribeStageCameraPreviewPreferences;
  const active = visible && configuration?.routeId === routeId;
  const ownerIdentity = active
    ? JSON.stringify([configuration.projectInstanceId, configuration.recordId])
    : null;
  const currentConfiguration = controller.stageInputConfiguration;

  useEffect(() => {
    const element = ref.current;
    if (!element || !ownerIdentity) return;
    const owner = element.ownerDocument;
    let pointer: { id: number; button: number } | null = null;
    let spaceDown = false;
    // A second mouse button is a chord, not a new pointer in Chromium.
    // Swallow the remainder of the canceled chord until all buttons release.
    let canceledChord = false;
    const flySteps: Record<string, [number, number, number]> = {
      w: [0, 0, -1],
      a: [-1, 0, 0],
      s: [0, 0, 1],
      d: [1, 0, 0],
      q: [0, -1, 0],
      e: [0, 1, 0],
    };
    const flyKeys = new Set<string>();
    let flyFrame: number | undefined;
    let boost = false;
    const clearFly = () => {
      flyKeys.clear();
      boost = false;
      if (flyFrame !== undefined) window.cancelAnimationFrame(flyFrame);
      flyFrame = undefined;
    };
    const flyTick = () => {
      flyFrame = undefined;
      if (pointer?.button !== 2 || !flyKeys.size) return;
      const delta: [number, number, number] = [0, 0, 0];
      for (const key of flyKeys) {
        const step = flySteps[key];
        if (step) for (let i = 0; i < 3; i++) delta[i] += step[i];
      }
      const length = Math.hypot(...delta);
      if (length)
        send({
          kind: 'fly',
          delta: delta.map((v) => (v / length) * (boost ? 4 : 1)) as typeof delta,
        });
      flyFrame = window.requestAnimationFrame(flyTick);
    };
    let hoverEpoch = ++hoverSequence;
    let hoverFrame: number | undefined;
    let pendingHover: Extract<Input, { kind: 'hover' }> | undefined;
    let nativeHover = false;
    const setCursor = (cursor: StageViewportCursor) => {
      if (element.style.cursor !== cursor) element.style.cursor = cursor;
    };
    const resetHover = () => {
      hoverEpoch = ++hoverSequence;
      pendingHover = undefined;
      if (hoverFrame !== undefined) window.cancelAnimationFrame(hoverFrame);
      hoverFrame = undefined;
      setCursor('default');
      if (nativeHover) {
        nativeHover = false;
        send({ kind: 'hover-clear' });
      }
    };
    const unsubscribeHover = subscribeStageViewportEvents(routeId, (event) => {
      const current = currentConfiguration();
      if (
        event.type === 'stage-viewport-hover' &&
        event.configurationId === current?.configurationId &&
        event.routeId === current.routeId &&
        event.hoverEpoch === hoverEpoch &&
        !pointer
      ) {
        setCursor(event.cursor);
        return true;
      }
    });
    let applyingNativePreferences = false;
    let lastSent: string | undefined;
    const refreshCameraPreferences = () => {
      const config = currentConfiguration();
      if (
        config?.routeId !== routeId ||
        JSON.stringify([config.projectInstanceId, config.recordId]) !== ownerIdentity
      )
        return;
      const prefs = usePreferencesStore.getState().cameraPreview;
      const placement =
        config.ownerKind !== 'room-preview' && prefs[cameraPreviewVisibilityKey(config.space)]
          ? { size: prefs.size, edge: prefs.edge, offset: prefs.offset }
          : null;
      const serialized = JSON.stringify(placement);
      if (lastSent === serialized) return;
      lastSent = serialized;
      if (!applyingNativePreferences && sendCameraPreview)
        void sendCameraPreview(placement).catch(() => {
          if (lastSent === serialized) lastSent = undefined;
        });
    };
    hoverResetRef.current = () => {
      resetHover();
      refreshCameraPreferences();
    };
    const unsubscribeCameraPreferences = subscribeCameraPreferences?.(
      (prefs: CameraPreviewPlacement) => {
        applyingNativePreferences = true;
        try {
          usePreferencesStore.getState().setCameraPreview(prefs);
        } finally {
          applyingNativePreferences = false;
        }
      },
    );
    const unsubscribePreferences = usePreferencesStore.subscribe((state, previous) => {
      if (state.cameraPreview !== previous.cameraPreview) refreshCameraPreferences();
    });
    refreshCameraPreferences();
    const send = (input: Input) => {
      const current = currentConfiguration();
      if (
        current?.routeId !== routeId ||
        JSON.stringify([current.projectInstanceId, current.recordId]) !== ownerIdentity
      )
        return;
      sendStageInput({ ...input, configurationId: current.configurationId, routeId });
    };
    const point = (event: MouseEvent): [number, number] => {
      const bounds = element.getBoundingClientRect();
      return [
        (event.clientX - bounds.left) / bounds.width,
        (event.clientY - bounds.top) / bounds.height,
      ];
    };
    const mouse = (kind: 'down' | 'move' | 'up', event: PointerEvent) =>
      send({
        kind,
        point: point(event),
        pointerId: event.pointerId,
        button: event.button,
        buttons: event.buttons,
        shiftKey: event.shiftKey,
        altKey: event.altKey,
        ...(event.ctrlKey ? { ctrlKey: true } : {}),
        ...(event.metaKey ? { metaKey: true } : {}),
        ...(spaceDown ? { spaceKey: true } : {}),
      });
    const hover = (event: PointerEvent) => {
      if (
        currentConfiguration()?.ownerKind === 'room-preview' ||
        pointer ||
        !event.isPrimary ||
        event.buttons
      )
        return;
      const normalized = point(event);
      if (!normalized.every((v) => Number.isFinite(v) && v >= 0 && v <= 1)) {
        resetHover();
        return;
      }
      hoverEpoch = ++hoverSequence;
      pendingHover = {
        kind: 'hover',
        point: normalized,
        hoverEpoch,
        shiftKey: event.shiftKey,
        ctrlKey: event.ctrlKey,
        altKey: event.altKey,
        metaKey: event.metaKey,
        spaceKey: spaceDown,
      };
      if (hoverFrame !== undefined) return;
      hoverFrame = window.requestAnimationFrame(() => {
        hoverFrame = undefined;
        const latest = pendingHover;
        pendingHover = undefined;
        if (latest && !pointer) {
          nativeHover = true;
          send(latest);
        }
      });
    };
    const stop = (event: Event) => {
      if (event.cancelable) event.preventDefault();
      event.stopPropagation();
    };
    const cancel = () => {
      pointer = null;
      resetHover();
      clearFly();
      spaceDown = false;
      send({ kind: 'cancel' });
    };
    const cancelRightChord = (event: MouseEvent) => {
      if (pointer?.button !== 0 || !(event.button === 2 || event.buttons & 2)) return false;
      canceledChord = true;
      cancel();
      stop(event);
      return true;
    };
    const swallowChord = (event: MouseEvent) => {
      if (!canceledChord) return false;
      if (event.buttons === 0) canceledChord = false;
      stop(event);
      return true;
    };
    const mouseDown = (event: MouseEvent) => {
      if (!swallowChord(event)) cancelRightChord(event);
    };
    const down = (event: PointerEvent) => {
      if (swallowChord(event) || cancelRightChord(event)) return;
      if (!event.isPrimary || pointer || ![0, 1, 2].includes(event.button)) return;
      resetHover();
      // Match the workbench PointerSensor: do not suppress pointer-down or
      // explicitly grab the pointer. Chromium handles the ordinary mouse
      // sequence; document listeners continue tracking outside the surface.
      event.stopPropagation();
      activateRef.current();
      element.focus({ preventScroll: true });
      pointer = { id: event.pointerId, button: event.button };
      mouse('down', event);
    };
    const move = (event: PointerEvent) => {
      if (swallowChord(event) || cancelRightChord(event)) return;
      if (pointer?.id !== event.pointerId) return;
      const mask = pointer.button === 0 ? 1 : pointer.button === 1 ? 4 : 2;
      if (!(event.buttons & mask)) {
        cancel();
        return;
      }
      stop(event);
      mouse('move', event);
    };
    const up = (event: PointerEvent) => {
      if (swallowChord(event)) return;
      if (pointer?.id !== event.pointerId || pointer.button !== event.button) return;
      stop(event);
      pointer = null;
      clearFly();
      mouse('up', event);
    };
    const canceled = (event: PointerEvent) => {
      if (pointer?.id === event.pointerId) cancel();
    };
    // Mouse compatibility events can still be delivered when a backend
    // drops PointerEvents. Normalize them with the original pointer identity.
    const mouseFallback = (event: MouseEvent, kind: 'move' | 'up') => {
      if (swallowChord(event) || (kind === 'move' && cancelRightChord(event))) return;
      if (!pointer) return;
      if (kind === 'up' && pointer.button !== event.button) return;
      const mask = pointer.button === 0 ? 1 : pointer.button === 1 ? 4 : 2;
      if (kind === 'move' && !(event.buttons & mask)) {
        cancel();
        return;
      }
      const id = pointer.id;
      if (kind === 'up') {
        pointer = null;
        clearFly();
      }
      stop(event);
      send({
        kind,
        point: point(event),
        pointerId: id,
        button: event.button,
        buttons: event.buttons,
        shiftKey: event.shiftKey,
        altKey: event.altKey,
        ...(event.ctrlKey ? { ctrlKey: true } : {}),
        ...(event.metaKey ? { metaKey: true } : {}),
        ...(spaceDown ? { spaceKey: true } : {}),
      });
    };
    const mouseMove = (event: MouseEvent) => mouseFallback(event, 'move');
    const mouseUp = (event: MouseEvent) => mouseFallback(event, 'up');
    const suppressNativeDrag = (event: Event) => {
      if (pointer) event.preventDefault();
    };
    const dragOver = (event: DragEvent) => {
      const current = currentConfiguration();
      if (
        pointer ||
        current?.ownerKind === 'room-preview' ||
        current?.space === 'world-3d' ||
        !event.dataTransfer?.types.includes(CANVAS_DROP_MIME)
      )
        return;
      stop(event);
      event.dataTransfer.dropEffect = 'copy';
    };
    const drop = (event: DragEvent) => {
      const current = currentConfiguration();
      if (
        pointer ||
        current?.ownerKind === 'room-preview' ||
        current?.space === 'world-3d' ||
        !event.dataTransfer?.types.includes(CANVAS_DROP_MIME)
      )
        return;
      stop(event);
      try {
        const record: unknown = JSON.parse(event.dataTransfer.getData(CANVAS_DROP_MIME));
        if (!isCanvasDropRecord(record) || record.projectInstanceId !== current?.projectInstanceId)
          return;
        activateRef.current();
        send({ kind: 'drop', point: point(event), record });
      } catch {
        // Ignore malformed or external drag data.
      }
    };
    const visibilityChanged = () => {
      if (owner.hidden) cancel();
    };
    const wheel = (event: WheelEvent) => {
      const current = currentConfiguration();
      if (current?.ownerKind === 'room-preview') return;
      stop(event);
      if (pointer) return;
      // DOM wheel units may be pixels, lines or pages. The port carries
      // CSS-pixel deltas regardless of the device's deltaMode.
      const unit = event.deltaMode === 1 ? 16 : event.deltaMode === 2 ? element.clientHeight : 1;
      const delta = event.deltaY * unit;
      activateRef.current();
      send({ kind: 'wheel', point: point(event), delta });
    };
    const key = (event: KeyboardEvent) => {
      const key = event.key.toLowerCase();
      if (event.isComposing) return;
      const current = currentConfiguration();
      if (!current) return;
      if (current?.ownerKind === 'room-preview') {
        if (
          key === 'escape' &&
          pointer &&
          !event.ctrlKey &&
          !event.metaKey &&
          !event.altKey &&
          !event.shiftKey
        ) {
          stop(event);
          cancel();
        } else if (
          shortcutsEnabledRef.current &&
          !event.repeat &&
          current.viewportShortcuts['viewport.cancel'].some((binding) =>
            matchesStageViewportShortcutBinding(event, binding),
          )
        ) {
          stop(event);
          send({ kind: 'clear-selection' });
        }
        return;
      }
      if (
        pointer?.button === 2 &&
        currentConfiguration()?.space !== 'canvas-2d' &&
        (Object.hasOwn(flySteps, key) || key === 'shift')
      ) {
        stop(event);
        boost = event.shiftKey || key === 'shift';
        if (Object.hasOwn(flySteps, key) && !event.ctrlKey && !event.metaKey && !event.altKey) {
          flyKeys.add(key);
          if (flyFrame === undefined) flyTick();
        }
        return;
      }
      if (!event.ctrlKey && !event.metaKey && !event.altKey) {
        if (event.code === 'Space') {
          stop(event);
          spaceDown = true;
          return;
        }
        if (key === 'escape' && pointer && !event.shiftKey) {
          stop(event);
          cancel();
          return;
        }
      }
      if (pointer) return;
      if (!shortcutsEnabledRef.current) return;
      const prefs = usePreferencesStore.getState();
      const matchesViewport = (id: ViewportHotkeyId) =>
        current.viewportShortcuts[id].some((binding) =>
          matchesStageViewportShortcutBinding(event, binding),
        );
      if (matchesViewport('viewport.toggleCameraPreview')) {
        stop(event);
        const visibility = cameraPreviewVisibilityKey(current?.space);
        if (!event.repeat)
          prefs.setCameraPreview({ [visibility]: !prefs.cameraPreview[visibility] });
        return;
      }
      const matchedViewportId = VIEWPORT_HOTKEY_IDS.find(
        (id): id is Exclude<ViewportHotkeyId, 'viewport.toggleCameraPreview'> =>
          id !== 'viewport.toggleCameraPreview' && matchesViewport(id),
      );
      if (!matchedViewportId) return;
      stop(event);
      if (event.repeat) return;
      if (matchedViewportId === 'viewport.cancel') send({ kind: 'clear-selection' });
      else if (matchedViewportId === 'viewport.frame') send({ kind: 'frame' });
      else if (shortcutRef.current)
        shortcutRef.current(matchedViewportId.slice('viewport.'.length));
      else if (ownerTabId)
        window.dispatchEvent(
          new CustomEvent('noveltea:stage-tool', {
            detail: { tabId: ownerTabId, tool: matchedViewportId.slice('viewport.'.length) },
          }),
        );
    };
    const keyUp = (event: KeyboardEvent) => {
      if (event.code === 'Space') spaceDown = false;
      flyKeys.delete(event.key.toLowerCase());
      boost = event.shiftKey;
      if (!flyKeys.size && flyFrame !== undefined) {
        window.cancelAnimationFrame(flyFrame);
        flyFrame = undefined;
      }
    };
    element.addEventListener('pointerdown', down);
    element.addEventListener('pointermove', hover);
    element.addEventListener('pointerleave', resetHover);
    owner.addEventListener('pointermove', move, { passive: false });
    owner.addEventListener('pointerup', up);
    owner.addEventListener('pointercancel', canceled);
    owner.addEventListener('mousedown', mouseDown);
    owner.addEventListener('mousemove', mouseMove, { passive: false });
    owner.addEventListener('mouseup', mouseUp);
    owner.addEventListener('dragstart', suppressNativeDrag);
    owner.addEventListener('visibilitychange', visibilityChanged);
    element.addEventListener('wheel', wheel, { passive: false });
    element.addEventListener('dragover', dragOver);
    element.addEventListener('drop', drop);
    element.addEventListener('contextmenu', stop);
    element.addEventListener('keydown', key);
    owner.addEventListener('keyup', keyUp);
    element.addEventListener('blur', cancel);
    window.addEventListener('blur', cancel);
    return () => {
      cancel();
      unsubscribePreferences();
      unsubscribeCameraPreferences?.();
      if (sendCameraPreview && lastSent && lastSent !== 'null')
        void sendCameraPreview(null).catch(() => undefined);
      unsubscribeHover();
      hoverResetRef.current = undefined;
      element.removeEventListener('pointerdown', down);
      element.removeEventListener('pointermove', hover);
      element.removeEventListener('pointerleave', resetHover);
      owner.removeEventListener('pointermove', move);
      owner.removeEventListener('pointerup', up);
      owner.removeEventListener('pointercancel', canceled);
      owner.removeEventListener('mousedown', mouseDown);
      owner.removeEventListener('mousemove', mouseMove);
      owner.removeEventListener('mouseup', mouseUp);
      owner.removeEventListener('dragstart', suppressNativeDrag);
      owner.removeEventListener('visibilitychange', visibilityChanged);
      element.removeEventListener('wheel', wheel);
      element.removeEventListener('dragover', dragOver);
      element.removeEventListener('drop', drop);
      element.removeEventListener('contextmenu', stop);
      element.removeEventListener('keydown', key);
      owner.removeEventListener('keyup', keyUp);
      element.removeEventListener('blur', cancel);
      window.removeEventListener('blur', cancel);
    };
  }, [
    ownerIdentity,
    routeId,
    ownerTabId,
    sendStageInput,
    sendCameraPreview,
    subscribeCameraPreferences,
    currentConfiguration,
  ]);

  if (!active) return null;
  return (
    <div
      ref={ref}
      tabIndex={0}
      aria-label={
        configuration.ownerKind === 'room-preview'
          ? 'Room viewport controls'
          : 'Stage viewport controls'
      }
      data-stage-viewport-input
      style={{ cursor: 'default' }}
      className="absolute inset-0 z-10 touch-none select-none outline-none"
    >
      {configuration.pickOnly && (
        <div
          role="status"
          className="pointer-events-none absolute top-3 left-1/2 -translate-x-1/2 whitespace-nowrap rounded bg-popover/95 px-3 py-1 text-xs text-popover-foreground shadow-md"
        >
          {t('stageNodePicker.prompt')}
        </div>
      )}
      <StageViewportReadoutBadge
        routeId={routeId}
        configurationId={configuration.configurationId}
      />
    </div>
  );
}
