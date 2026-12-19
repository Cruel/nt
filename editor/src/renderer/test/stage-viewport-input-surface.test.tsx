import { effectiveViewportShortcutBindings } from '../../shared/preview-protocol';
import { act, fireEvent, render, screen } from '@testing-library/react';
import { describe, expect, it, vi } from 'vite-plus/test';
import { usePreferencesStore } from '@/stores/preferences-store';
import { DEFAULT_CAMERA_PREVIEW } from '../../shared/camera-preview-preferences';
import { StageViewportInputSurface } from '@/preview/StageViewportInputSurface';
import type { EnginePreviewController } from '@/hooks/use-engine-preview';
import type { StageViewportEditConfig } from '../../shared/preview-protocol';

describe('top-level Stage viewport input capture', () => {
  it('toggles only the active coordinate space using the shared shortcut', () => {
    usePreferencesStore.getState().setCameraPreview(DEFAULT_CAMERA_PREVIEW);
    let config: StageViewportEditConfig = {
      configurationId: 'camera-toggle',
      routeId: 'lease-1',
      projectInstanceId: 'project',
      recordId: 'stage',
      revision: 'sha256:' + 'a'.repeat(64),
      nodePath: [],
      viewportShortcuts: effectiveViewportShortcutBindings({}, 'linux'),
      hostInput: true,
      space: 'world-3d',
    };
    let listener: (() => void) | undefined;
    const controller = {
      stageInputConfiguration: () => config,
      subscribeStageInputConfiguration: (next: () => void) => {
        listener = next;
        return () => {
          listener = undefined;
        };
      },
      sendStageInput: vi.fn(),
      setStageCameraPreview: vi.fn().mockResolvedValue(undefined),
    } as unknown as EnginePreviewController;
    const { unmount } = render(
      <StageViewportInputSurface
        controller={controller}
        routeId="lease-1"
        visible
        activate={() => {}}
      />,
    );
    const key = () =>
      fireEvent.keyDown(screen.getByLabelText('Stage viewport controls'), { key: 'p' });
    key();
    expect(usePreferencesStore.getState().cameraPreview).toMatchObject({
      worldEnabled: true,
      canvasEnabled: false,
    });
    act(() => {
      config = { ...config, space: 'canvas-2d' };
      listener?.();
    });
    key();
    expect(usePreferencesStore.getState().cameraPreview).toMatchObject({
      worldEnabled: true,
      canvasEnabled: true,
    });
    key();
    expect(usePreferencesStore.getState().cameraPreview).toMatchObject({
      worldEnabled: true,
      canvasEnabled: false,
    });
    act(() => {
      config = { ...config, space: 'world-3d' };
      listener?.();
    });
    key();
    expect(usePreferencesStore.getState().cameraPreview).toMatchObject({
      worldEnabled: false,
      canvasEnabled: false,
    });
    unmount();
    usePreferencesStore.getState().setCameraPreview(DEFAULT_CAMERA_PREVIEW);
  });

  it('fires modifier-chord viewport hotkey overrides for camera preview and tools', () => {
    usePreferencesStore.getState().setCameraPreview(DEFAULT_CAMERA_PREVIEW);
    usePreferencesStore.getState().setHotkeyOverrides({
      'viewport.toggleCameraPreview': 'Mod+Alt+P',
      'viewport.move': 'Mod+Alt+M',
    });
    const onToolShortcut = vi.fn();
    const config: StageViewportEditConfig = {
      configurationId: 'modifier-override',
      routeId: 'lease-mod',
      projectInstanceId: 'project',
      recordId: 'stage',
      revision: 'sha256:' + 'b'.repeat(64),
      nodePath: [],
      viewportShortcuts: effectiveViewportShortcutBindings(
        usePreferencesStore.getState().hotkeys,
        'linux',
      ),
      hostInput: true,
      space: 'world-3d',
    };
    const controller = {
      stageInputConfiguration: () => config,
      subscribeStageInputConfiguration: () => () => undefined,
      sendStageInput: vi.fn(),
      setStageCameraPreview: vi.fn().mockResolvedValue(undefined),
    } as unknown as EnginePreviewController;
    const { unmount } = render(
      <StageViewportInputSurface
        controller={controller}
        routeId="lease-mod"
        visible
        activate={() => {}}
        onToolShortcut={onToolShortcut}
      />,
    );
    const surface = screen.getByLabelText('Stage viewport controls');
    fireEvent.keyDown(surface, { key: 'p', code: 'KeyP', ctrlKey: true, altKey: true });
    expect(usePreferencesStore.getState().cameraPreview.worldEnabled).toBe(true);

    fireEvent.keyDown(surface, { key: 'm', code: 'KeyM', ctrlKey: true, altKey: true });
    expect(onToolShortcut).toHaveBeenCalledWith('move');

    unmount();
    usePreferencesStore.getState().resetAllHotkeys();
    usePreferencesStore.getState().setCameraPreview(DEFAULT_CAMERA_PREVIEW);
  });

  it('suppresses viewport tool and camera-preview shortcuts when shortcutsEnabled is false', () => {
    usePreferencesStore.getState().setCameraPreview(DEFAULT_CAMERA_PREVIEW);
    const onToolShortcut = vi.fn();
    const sendStageInput = vi.fn();
    const config: StageViewportEditConfig = {
      configurationId: 'background-group',
      routeId: 'lease-bg',
      projectInstanceId: 'project',
      recordId: 'stage',
      revision: 'sha256:' + 'c'.repeat(64),
      nodePath: [],
      viewportShortcuts: effectiveViewportShortcutBindings({}, 'linux'),
      hostInput: true,
      space: 'world-3d',
    };
    const controller = {
      stageInputConfiguration: () => config,
      subscribeStageInputConfiguration: () => () => undefined,
      sendStageInput,
      setStageCameraPreview: vi.fn().mockResolvedValue(undefined),
    } as unknown as EnginePreviewController;
    const { unmount } = render(
      <StageViewportInputSurface
        controller={controller}
        routeId="lease-bg"
        visible
        shortcutsEnabled={false}
        activate={() => {}}
        onToolShortcut={onToolShortcut}
      />,
    );
    const surface = screen.getByLabelText('Stage viewport controls');
    fireEvent.keyDown(surface, { key: 'w', code: 'KeyW' });
    fireEvent.keyDown(surface, { key: 'f', code: 'KeyF' });
    fireEvent.keyDown(surface, { key: 'p', code: 'KeyP' });
    fireEvent.keyDown(surface, { key: 'Escape', code: 'Escape' });
    expect(onToolShortcut).not.toHaveBeenCalled();
    expect(sendStageInput).not.toHaveBeenCalled();
    expect(usePreferencesStore.getState().cameraPreview.worldEnabled).toBe(false);
    unmount();
    usePreferencesStore.getState().setCameraPreview(DEFAULT_CAMERA_PREVIEW);
  });

  it('normalizes document-level motion without grabbing the pointer, forwards camera keys, and cancels on lease loss', () => {
    let config: StageViewportEditConfig | null = {
      configurationId: 'edit-1',
      routeId: 'lease-1',
      projectInstanceId: 'project',
      recordId: 'stage',
      revision: 'sha256:' + 'a'.repeat(64),
      nodePath: [],
      viewportShortcuts: effectiveViewportShortcutBindings({}, 'linux'),
      hostInput: true,
    };
    let listener: (() => void) | undefined;
    const send = vi.fn();
    const activate = vi.fn();
    const controller = {
      stageInputConfiguration: () => config,
      subscribeStageInputConfiguration: (next: () => void) => {
        listener = next;
        return () => {
          listener = undefined;
        };
      },
      sendStageInput: send,
    } as unknown as EnginePreviewController;
    render(
      <StageViewportInputSurface
        controller={controller}
        routeId="lease-1"
        ownerTabId="stage-tab"
        visible
        activate={activate}
      />,
    );
    const element = screen.getByLabelText('Stage viewport controls');
    const capture = vi.fn();
    Object.assign(element, {
      getBoundingClientRect: () => ({ left: 100, top: 200, width: 400, height: 200 }),
      setPointerCapture: capture,
    });
    function pointer(
      type: string,
      x: number,
      y: number,
      button: number,
      buttons: number,
      shiftKey = false,
    ) {
      const event = new MouseEvent(type, {
        clientX: x,
        clientY: y,
        button,
        buttons,
        shiftKey,
        bubbles: true,
        cancelable: true,
      });
      Object.defineProperties(event, { pointerId: { value: 9 }, isPrimary: { value: true } });
      fireEvent(element, event);
    }
    pointer('pointerdown', 300, 300, 0, 1);
    pointer('pointermove', 340, 320, -1, 1);
    expect(capture).not.toHaveBeenCalled();
    expect(send).toHaveBeenLastCalledWith({
      kind: 'move',
      configurationId: 'edit-1',
      routeId: 'lease-1',
      point: [0.6, 0.6],
      pointerId: 9,
      button: -1,
      buttons: 1,
      shiftKey: false,
      altKey: false,
    });
    fireEvent.mouseMove(document.body, { clientX: 360, clientY: 340, buttons: 1 });
    expect(send).toHaveBeenLastCalledWith(
      expect.objectContaining({ kind: 'move', point: [0.65, 0.7], pointerId: 9 }),
    );
    fireEvent.mouseUp(document.body, { clientX: 360, clientY: 340, button: 0, buttons: 0 });
    expect(send).toHaveBeenLastCalledWith(
      expect.objectContaining({ kind: 'up', point: [0.65, 0.7], pointerId: 9 }),
    );
    // Chromium emits pointermove/mousedown rather than a second pointerdown
    // when the right button is pressed while the left is held.
    pointer('pointerdown', 300, 300, 0, 1);
    pointer('pointermove', 320, 300, 2, 3);
    expect(send).toHaveBeenLastCalledWith(expect.objectContaining({ kind: 'cancel' }));
    const afterCancel = send.mock.calls.length;
    fireEvent.mouseDown(document.body, { button: 2, buttons: 3 });
    fireEvent.mouseUp(document.body, { button: 0, buttons: 2 });
    fireEvent.mouseUp(document.body, { button: 2, buttons: 0 });
    expect(send).toHaveBeenCalledTimes(afterCancel);

    // Mouse-only chord when the backend omits PointerEvents.
    pointer('pointerdown', 300, 300, 0, 1);
    fireEvent.mouseDown(document.body, { button: 2, buttons: 3 });
    expect(send).toHaveBeenLastCalledWith(expect.objectContaining({ kind: 'cancel' }));
    const afterFallbackCancel = send.mock.calls.length;
    fireEvent.mouseUp(document.body, { button: 2, buttons: 1 });
    fireEvent.mouseUp(document.body, { button: 0, buttons: 0 });
    expect(send).toHaveBeenCalledTimes(afterFallbackCancel);
    pointer('pointerdown', 300, 300, 2, 2, true);
    pointer('pointermove', 320, 300, -1, 2, true);
    fireEvent.keyDown(element, { key: 'w' });
    expect(send).toHaveBeenLastCalledWith({
      kind: 'fly',
      configurationId: 'edit-1',
      routeId: 'lease-1',
      delta: [0, 0, -1],
    });
    fireEvent.blur(element);
    expect(send).toHaveBeenLastCalledWith({
      kind: 'cancel',
      configurationId: 'edit-1',
      routeId: 'lease-1',
    });
    Object.defineProperty(element, 'clientHeight', { value: 200 });
    for (const [deltaMode, deltaY, expected] of [
      [0, 12, 12],
      [1, 3, 48],
      [2, -1, -200],
    ]) {
      fireEvent.wheel(element, { clientX: 300, clientY: 300, deltaMode, deltaY });
      expect(send).toHaveBeenLastCalledWith({
        kind: 'wheel',
        configurationId: 'edit-1',
        routeId: 'lease-1',
        point: [0.5, 0.5],
        delta: expected,
      });
    }
    act(() => {
      config = null;
      listener?.();
    });
    expect(capture).not.toHaveBeenCalled();
    expect(screen.queryByLabelText('Stage viewport controls')).toBeNull();
    expect(activate).toHaveBeenCalledTimes(7);
  });
});
