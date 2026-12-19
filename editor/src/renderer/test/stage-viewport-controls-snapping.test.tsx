import { effectiveViewportShortcutBindings } from '../../shared/preview-protocol';
import { act, fireEvent, render, screen } from '@testing-library/react';
import { describe, expect, it, vi } from 'vite-plus/test';
import type { EnginePreviewController } from '@/hooks/use-engine-preview';
import { StageViewportInputSurface } from '@/preview/StageViewportInputSurface';
import { dispatchStageViewportEvent } from '@/preview/stage-viewport-events';
import {
  defaultStageViewportSnap,
  isStageViewportSnapConfig,
  type StageViewportEditConfig,
  type StageViewportDragEvent,
} from '../../shared/preview-protocol';

function setup() {
  const configuration: StageViewportEditConfig = {
    configurationId: 'edit-1',
    routeId: 'lease-1',
    projectInstanceId: 'project',
    recordId: 'stage',
    revision: 'sha256:' + 'a'.repeat(64),
    nodePath: [],
    viewportShortcuts: effectiveViewportShortcutBindings({}, 'linux'),
    hostInput: true,
    space: 'world-3d',
  };
  const send = vi.fn();
  const controller = {
    stageInputConfiguration: () => configuration,
    subscribeStageInputConfiguration: () => () => {},
    sendStageInput: send,
  } as unknown as EnginePreviewController;
  const surface = (visible: boolean) => (
    <StageViewportInputSurface
      controller={controller}
      routeId="lease-1"
      ownerTabId="stage-tab"
      visible={visible}
      activate={() => {}}
    />
  );
  const view = render(surface(true));
  const element = screen.getByLabelText('Stage viewport controls');
  Object.assign(element, {
    getBoundingClientRect: () => ({ left: 0, top: 0, width: 100, height: 100 }),
  });
  const pointer = (type: string, button: number, buttons: number) => {
    const event = new MouseEvent(type, { button, buttons, bubbles: true, cancelable: true });
    Object.defineProperties(event, { pointerId: { value: 9 }, isPrimary: { value: true } });
    fireEvent(element, event);
  };
  return { send, element, pointer, hide: () => view.rerender(surface(false)) };
}

describe('Stage Edit controls and native snapping', () => {
  it('uses the documented finite positive defaults in each space', () => {
    expect(defaultStageViewportSnap('world-3d')).toEqual({
      enabled: false,
      moveStep: 0.25,
      rotateStepDeg: 15,
      scaleStep: 0.1,
    });
    const canvas = defaultStageViewportSnap('canvas-2d');
    expect(canvas.moveStep).toBe(8);
    expect(isStageViewportSnapConfig(canvas)).toBe(true);
    for (const value of [0, -1, NaN, Infinity, 1e100, 1e-100]) {
      expect(isStageViewportSnapConfig({ ...canvas, moveStep: value })).toBe(false);
    }
  });

  it('routes idle tools separately from held RMB Fly and cancels on release', () => {
    const { send, element, pointer, hide } = setup();
    const onTool = vi.fn();
    window.addEventListener('noveltea:stage-tool', onTool);
    try {
      fireEvent.keyDown(element, { key: 'r' });
      expect(onTool).toHaveBeenCalledWith(
        expect.objectContaining({
          detail: expect.objectContaining({ tool: 'scale' }),
        }),
      );
      onTool.mockClear();
      pointer('pointerdown', 2, 2);
      fireEvent.keyDown(element, { key: 'w', shiftKey: true });
      expect(send).toHaveBeenLastCalledWith(
        expect.objectContaining({ kind: 'fly', delta: [0, 0, -4] }),
      );
      fireEvent.keyDown(element, { key: 'q' });
      expect(onTool).not.toHaveBeenCalled();
      pointer('pointerup', 2, 0);
      fireEvent.keyDown(element, { key: 'w' });
      expect(onTool).toHaveBeenCalledWith(
        expect.objectContaining({
          detail: expect.objectContaining({ tool: 'move' }),
        }),
      );
      fireEvent.keyDown(element, { key: 'f' });
      expect(send).toHaveBeenLastCalledWith(expect.objectContaining({ kind: 'frame' }));
      fireEvent.keyDown(element, { key: 'Escape' });
      expect(send).toHaveBeenLastCalledWith(expect.objectContaining({ kind: 'clear-selection' }));
      hide();
      expect(screen.queryByLabelText('Stage viewport controls')).toBeNull();
    } finally {
      window.removeEventListener('noveltea:stage-tool', onTool);
    }
  });

  it('renders only the matching native drag readout, retaining the latched fallback until release', () => {
    const { hide } = setup();
    const base = {
      version: 1 as const,
      type: 'stage-viewport-drag' as const,
      configurationId: 'edit-1',
      routeId: 'lease-1',
      dragId: 'drag-1',
    };
    const dispatch = (event: StageViewportDragEvent) =>
      act(() => {
        dispatchStageViewportEvent('lease-1', event);
      });
    dispatch({ ...base, phase: 'begin', handle: 'Rotate · X', localFallback: true });
    expect(screen.getByText('Rotate · X')).toBeTruthy();
    expect(screen.getByText('Local — exact TRS fallback')).toBeTruthy();
    dispatch({ ...base, phase: 'update', position: [1, 2, 3], deltaSummary: '+15.00°' });
    expect(screen.getByText('+15.00°')).toBeTruthy();
    dispatch({ ...base, configurationId: 'old', phase: 'cancel' });
    expect(screen.getByText('+15.00°')).toBeTruthy();
    dispatch({ ...base, phase: 'release', position: [1, 2, 3] });
    expect(screen.queryByText('+15.00°')).toBeNull();
    dispatch({ ...base, phase: 'begin', handle: 'Move · Free' });
    hide();
    expect(screen.queryByText('Move · Free')).toBeNull();
  });

  it.each(['blur', 'pointercancel', 'visibilitychange'] as const)(
    'clears Fly ownership and its scheduled animation on %s',
    (reason) => {
      const { send, element, pointer, hide } = setup();
      const cancelled = vi.spyOn(window, 'cancelAnimationFrame');
      const onTool = vi.fn();
      window.addEventListener('noveltea:stage-tool', onTool);
      try {
        pointer('pointerdown', 2, 2);
        fireEvent.keyDown(element, { key: 'w' });
        expect(send).toHaveBeenLastCalledWith(expect.objectContaining({ kind: 'fly' }));
        if (reason === 'blur') fireEvent.blur(element);
        else if (reason === 'pointercancel') pointer('pointercancel', 2, 0);
        else {
          const hidden = vi.spyOn(document, 'hidden', 'get').mockReturnValue(true);
          fireEvent(document, new Event('visibilitychange'));
          hidden.mockRestore();
        }
        expect(send).toHaveBeenLastCalledWith(expect.objectContaining({ kind: 'cancel' }));
        expect(cancelled).toHaveBeenCalled();
        // The same keys now choose tools; no stale held movement is emitted.
        fireEvent.keyDown(element, { key: 'e' });
        expect(onTool).toHaveBeenCalledWith(
          expect.objectContaining({
            detail: expect.objectContaining({ tool: 'rotate' }),
          }),
        );
        pointer('pointerdown', 2, 2);
        fireEvent.keyDown(element, { key: 'd' });
        expect(send).toHaveBeenLastCalledWith(
          expect.objectContaining({ kind: 'fly', delta: [1, 0, 0] }),
        );
        hide();
      } finally {
        cancelled.mockRestore();
        window.removeEventListener('noveltea:stage-tool', onTool);
      }
    },
  );
});
