import { effectiveViewportShortcutBindings } from '../../shared/preview-protocol';
import { act, fireEvent, render, screen } from '@testing-library/react';
import { afterEach, expect, it, vi } from 'vite-plus/test';
import { StageViewportInputSurface } from '@/preview/StageViewportInputSurface';
import type { StageViewportEditConfig } from '../../shared/preview-protocol';
import { usePreferencesStore } from '@/stores/preferences-store';
import type { EnginePreviewController } from '@/hooks/use-engine-preview';
import {
  DEFAULT_CAMERA_PREVIEW,
  type CameraPreviewPlacement,
} from '../../shared/camera-preview-preferences';

afterEach(() => {
  vi.restoreAllMocks();
  usePreferencesStore.getState().setCameraPreview(DEFAULT_CAMERA_PREVIEW);
});

it('forwards ordinary input and persists native preference reports without echoing them', () => {
  vi.spyOn(HTMLElement.prototype, 'getBoundingClientRect').mockReturnValue({
    x: 0,
    y: 0,
    left: 0,
    top: 0,
    right: 1000,
    bottom: 600,
    width: 1000,
    height: 600,
    toJSON: () => ({}),
  });
  usePreferencesStore.getState().setCameraPreview({ worldEnabled: true });
  const config: StageViewportEditConfig = {
    configurationId: 'inset-drag',
    routeId: 'lease-1',
    projectInstanceId: 'project',
    recordId: 'stage',
    revision: 'sha256:' + 'a'.repeat(64),
    nodePath: [],
    viewportShortcuts: effectiveViewportShortcutBindings({}, 'linux'),
    hostInput: true,
    space: 'world-3d',
  };
  const send = vi.fn().mockResolvedValue(undefined);
  const input = vi.fn();
  let receive: ((prefs: CameraPreviewPlacement) => void) | undefined;
  const controller = {
    stageInputConfiguration: () => config,
    subscribeStageInputConfiguration: () => () => {},
    sendStageInput: input,
    setStageCameraPreview: send,
    subscribeStageCameraPreviewPreferences: (listener: typeof receive) => {
      receive = listener;
      return () => {
        receive = undefined;
      };
    },
  } as unknown as EnginePreviewController;
  const { unmount } = render(
    <StageViewportInputSurface
      controller={controller}
      routeId="lease-1"
      visible
      activate={() => {}}
    />,
  );
  const surface = screen.getByLabelText('Stage viewport controls');
  expect(surface.querySelector('[data-stage-camera-preview]')).toBeNull();
  expect(send).toHaveBeenLastCalledWith({ size: 30, edge: 'bottom', offset: 1 });
  const down = new MouseEvent('pointerdown', {
    button: 0,
    buttons: 1,
    clientX: 750,
    clientY: 500,
    bubbles: true,
  });
  Object.defineProperties(down, { pointerId: { value: 9 }, isPrimary: { value: true } });
  fireEvent(surface, down);
  expect(surface).toHaveFocus();
  fireEvent.mouseMove(document.body, { clientX: 70, clientY: 250, buttons: 1 });
  fireEvent.mouseUp(document.body, { button: 0, clientX: 70, clientY: 250, buttons: 0 });
  expect(input.mock.calls.map(([message]) => message.kind)).toEqual(['down', 'move', 'up']);
  expect(usePreferencesStore.getState().cameraPreview).toMatchObject({
    size: 30,
    edge: 'bottom',
    offset: 1,
  });
  act(() => receive?.({ size: 30, edge: 'left', offset: 0.45 }));
  expect(usePreferencesStore.getState().cameraPreview).toMatchObject({
    size: 30,
    edge: 'left',
    offset: 0.45,
  });
  expect(send).toHaveBeenCalledTimes(1);
  fireEvent.wheel(surface, { clientX: 100, clientY: 250, deltaY: -100 });
  expect(input).toHaveBeenLastCalledWith(
    expect.objectContaining({ kind: 'wheel', delta: -100, point: [0.1, 250 / 600] }),
  );
  act(() => receive?.({ size: 35, edge: 'left', offset: 0.45 }));
  expect(usePreferencesStore.getState().cameraPreview.size).toBe(35);
  expect(send).toHaveBeenCalledTimes(1);
  act(() => usePreferencesStore.getState().setCameraPreview({ size: 40 }));
  expect(send).toHaveBeenLastCalledWith({ size: 40, edge: 'left', offset: 0.45 });
  fireEvent.keyDown(document.activeElement!, { key: 'p' });
  expect(send).toHaveBeenLastCalledWith(null);
  fireEvent.keyDown(document.activeElement!, { key: 'p' });
  expect(send).toHaveBeenLastCalledWith({ size: 40, edge: 'left', offset: 0.45 });
  unmount();
  expect(send).toHaveBeenLastCalledWith(null);
  expect(receive).toBeUndefined();
});
