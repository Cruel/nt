import { effectiveViewportShortcutBindings } from '../../shared/preview-protocol';
import { act, fireEvent, render, screen } from '@testing-library/react';
import { describe, expect, it, vi } from 'vite-plus/test';
import { StageViewportInputSurface } from '@/preview/StageViewportInputSurface';
import { dispatchStageViewportEvent } from '@/preview/stage-viewport-events';
import type { EnginePreviewController } from '@/hooks/use-engine-preview';
import type {
  StageViewportEditConfig,
  StageViewportHoverEvent,
} from '../../shared/preview-protocol';

describe('Stage viewport hover', () => {
  it('coalesces only the latest bounded sample and rejects replies across interaction boundaries', () => {
    vi.useFakeTimers();
    try {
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
      const view = render(
        <StageViewportInputSurface
          controller={controller}
          routeId="lease-1"
          ownerTabId="stage-tab"
          visible
          activate={vi.fn()}
        />,
      );
      const element = screen.getByLabelText('Stage viewport controls');
      element.getBoundingClientRect = () =>
        ({ left: 100, top: 200, width: 400, height: 200 }) as DOMRect;
      const pointer = (type: string, x: number, y: number, buttons = 0) => {
        const event = new MouseEvent(type, {
          clientX: x,
          clientY: y,
          buttons,
          button: 0,
          shiftKey: true,
          altKey: true,
          bubbles: true,
          cancelable: true,
        });
        Object.defineProperties(event, { pointerId: { value: 9 }, isPrimary: { value: true } });
        fireEvent(element, event);
      };
      const frame = () => {
        act(() => {
          vi.advanceTimersToNextFrame();
        });
      };
      pointer('pointermove', 150, 240);
      pointer('pointermove', 300, 300);
      expect(send).not.toHaveBeenCalled();
      frame();
      expect(send).toHaveBeenCalledTimes(1);
      const sample = send.mock.lastCall![0];
      expect(sample).toMatchObject({
        kind: 'hover',
        point: [0.5, 0.5],
        shiftKey: true,
        altKey: true,
        ctrlKey: false,
        metaKey: false,
        spaceKey: false,
      });
      expect(sample.hoverEpoch).toBeGreaterThan(0);
      const reply: StageViewportHoverEvent = {
        version: 1,
        type: 'stage-viewport-hover',
        configurationId: 'edit-1',
        routeId: 'lease-1',
        hoverEpoch: sample.hoverEpoch,
        cursor: 'move',
      };
      const deliver = (event = reply) => dispatchStageViewportEvent('lease-1', event);
      expect(deliver({ ...reply, configurationId: 'old' })).toBe(false);
      expect(deliver({ ...reply, routeId: 'old' })).toBe(false);
      expect(deliver()).toBe(true);
      expect(element.style.cursor).toBe('move');
      pointer('pointermove', 400, 350);
      expect(deliver()).toBe(false);
      frame();
      const next = { ...reply, hoverEpoch: send.mock.lastCall![0].hoverEpoch };
      expect(next.hoverEpoch).toBeGreaterThan(reply.hoverEpoch);
      expect(deliver(next)).toBe(true);
      pointer('pointerleave', 600, 400);
      expect(element.style.cursor).toBe('default');
      expect(deliver(next)).toBe(false);
      expect(send).toHaveBeenLastCalledWith({
        kind: 'hover-clear',
        configurationId: 'edit-1',
        routeId: 'lease-1',
      });
      pointer('pointermove', 600, 400);
      frame();
      expect(send).toHaveBeenCalledTimes(3);
      pointer('pointermove', 300, 300);
      frame();
      const third = { ...reply, hoverEpoch: send.mock.lastCall![0].hoverEpoch };
      expect(deliver(third)).toBe(true);
      pointer('pointerdown', 300, 300, 1);
      expect(element.style.cursor).toBe('default');
      expect(deliver(third)).toBe(false);
      pointer('pointerup', 300, 300);
      pointer('pointermove', 300, 300);
      frame();
      const fourth = { ...reply, hoverEpoch: send.mock.lastCall![0].hoverEpoch };
      expect(deliver(fourth)).toBe(true);
      const sweepStart = send.mock.calls.length;
      let epoch = fourth.hoverEpoch;
      for (let i = 0; i < 120; i++) {
        const x = 110 + (i % 100) * 3;
        pointer('pointermove', x, 240);
        pointer('pointermove', x + 1, 260);
        pointer('pointermove', x + 2, 280);
        expect(send).toHaveBeenCalledTimes(sweepStart + i);
        frame();
        expect(send).toHaveBeenCalledTimes(sweepStart + i + 1);
        const latest = send.mock.lastCall![0];
        expect(latest).toMatchObject({ kind: 'hover', point: [(x + 2 - 100) / 400, 0.4] });
        expect(latest.hoverEpoch).toBeGreaterThan(epoch);
        epoch = latest.hoverEpoch;
        expect(deliver({ ...reply, hoverEpoch: epoch })).toBe(true);
      }
      act(() => {
        config = { ...config!, revision: 'sha256:' + 'b'.repeat(64) };
        listener?.();
      });
      expect(element.style.cursor).toBe('default');
      expect(deliver(fourth)).toBe(false);
      pointer('pointermove', 300, 300);
      act(() => {
        config = null;
        listener?.();
      });
      const count = send.mock.calls.length;
      frame();
      expect(send).toHaveBeenCalledTimes(count);
      expect(screen.queryByLabelText('Stage viewport controls')).toBeNull();
      expect(deliver(fourth)).toBe(false);
      view.unmount();
    } finally {
      vi.useRealTimers();
    }
  });
});
