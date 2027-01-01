// @vitest-environment jsdom
import { act, cleanup, fireEvent, render, screen, waitFor, within } from '@testing-library/react';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vite-plus/test';
import { useEffect } from 'react';
import { InspectorSection } from '@/editors/stages/inspector/InspectorSection';
import { ScrubNumberField } from '@/editors/stages/inspector/ScrubNumberField';
import { canvasSubtreeBounds } from '@/editors/stages/canvas-subtree-bounds';
import { StageTransformInspector } from '@/editors/stages/inspector/StageTransformInspector';
import { StageGridMeshField } from '@/editors/stages/inspector/StageGridMeshField';
import { VecField } from '@/editors/stages/inspector/VecField';
import { StageEditor } from '@/editors/stages/StageEditor';
import { useCommandStore } from '@/commands/command-store';
import { useProjectStore } from '@/project/project-store';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { defaultLayoutData } from '../../shared/project-schema/authoring-layouts';
import { defaultRoomData } from '../../shared/project-schema/authoring-rooms';
import { admitNativeRendererCommandFixture } from '../test-support/native-acknowledged-command-fixture';
import type {
  AppliedPreviewDocumentResult,
  StageTransientClear,
  StageTransientPatch,
} from '../../shared/focused-preview-contracts';
import type { PreviewHostLease } from '@/preview/preview-host-pool';

const host = vi.hoisted(() => ({
  configure: vi.fn().mockResolvedValue(undefined),
  finish: vi.fn().mockResolvedValue(undefined),
  clear: vi.fn().mockResolvedValue(undefined),
  transientPatch: vi
    .fn<(patch: StageTransientPatch) => Promise<void>>()
    .mockResolvedValue(undefined),
  transientClear: vi
    .fn<(clear: StageTransientClear) => Promise<void>>()
    .mockResolvedValue(undefined),
  transientCommitted: vi
    .fn<(clear: StageTransientClear) => Promise<void>>()
    .mockResolvedValue(undefined),
}));

vi.mock('@/preview/DerivedPreviewPane', () => {
  let committed: AppliedPreviewDocumentResult | null = null;
  const lease = {
    leaseId: 'inspector-test-lease',
    committedFocusedResult: () => committed,
    send: (command: (controller: unknown) => Promise<unknown>) =>
      command({
        setStageViewportEdit: host.configure,
        finishStageViewportDrag: host.finish,
        clearStageViewportOverlays: host.clear,
        applyStageTransientPatch: host.transientPatch,
        clearStageTransientPatch: host.transientClear,
        markStageTransientCommitted: host.transientCommitted,
        setFocusedPreviewSampleTime: vi.fn().mockResolvedValue(undefined),
        setFocusedControllerMode: vi.fn().mockResolvedValue(undefined),
        isFocusedControllerActive: () => false,
        subscribeFocusedControllerState: () => () => undefined,
      }),
  } as unknown as PreviewHostLease;
  return {
    DerivedPreviewPane: ({
      root,
      onLease,
      onFocusedDocumentApplied,
    }: {
      root?: { recordId: string };
      onLease?: (lease: PreviewHostLease) => void;
      onFocusedDocumentApplied?: (result: AppliedPreviewDocumentResult) => void;
    }) => {
      const project = useProjectStore((state) => state.projectInstanceId);
      const revision = useProjectStore((state) => state.projectRevision);
      useEffect(() => {
        onLease?.(lease);
      }, [onLease]);
      useEffect(() => {
        committed = {
          disposition: 'applied',
          kind: 'stage-preview',
          recordId: root?.recordId ?? 'hall',
          projectInstanceId: project!,
          revision: `sha256:${revision.toString(16).padStart(64, '0')}`,
          resourceStageGeneration: revision,
          sampleGeneration: revision + 1,
        };
        onFocusedDocumentApplied?.(committed);
      }, [onFocusedDocumentApplied, project, revision, root?.recordId]);
      return <div>Native preview</div>;
    },
  };
});

const tab = {
  id: 'tab:stage-detail:stages:hall',
  title: 'Hall',
  editorType: 'stage-detail',
  resource: {
    kind: 'record' as const,
    stableId: 'record:stages:hall',
    collection: 'stages',
    entityId: 'hall',
  },
};

describe('Shared Stage Inspector primitives', () => {
  afterEach(() => {
    cleanup();
  });

  it('toggles InspectorSection collapse and triggers header Remove', () => {
    const onRemove = vi.fn();
    render(
      <InspectorSection title="Camera" onRemove={onRemove} removeLabel="Remove Camera">
        <div>Camera body</div>
      </InspectorSection>,
    );

    const toggle = screen.getByRole('button', { name: 'Camera' });
    expect(toggle).toHaveAttribute('aria-expanded', 'true');
    expect(screen.getByText('Camera body')).toBeInTheDocument();

    fireEvent.click(toggle);
    expect(toggle).toHaveAttribute('aria-expanded', 'false');
    expect(screen.queryByText('Camera body')).not.toBeInTheDocument();

    fireEvent.click(screen.getByRole('button', { name: 'Remove Camera' }));
    expect(onRemove).toHaveBeenCalledTimes(1);
  });

  it('supports direct numeric typing, bounds validation, keyboard stepping, axis drag-scrubbing, Shift precision, and Escape / net-zero cancel', async () => {
    const onScrub = vi.fn();
    const onScrubCancel = vi.fn();
    const onCommit = vi.fn();

    const { container, rerender } = render(
      <ScrubNumberField
        axis="x"
        label="Position"
        value={10}
        min={0}
        max={100}
        step={1}
        dragPixelsPerStep={4}
        onScrub={onScrub}
        onScrubCancel={onScrubCancel}
        onCommit={onCommit}
      />,
    );

    const input = screen.getByLabelText('Position X');
    expect(input).toHaveValue('10');

    // Direct valid edit
    fireEvent.focus(input);
    fireEvent.change(input, { target: { value: '25.5' } });
    fireEvent.keyDown(input, { key: 'Enter' });
    expect(onCommit).toHaveBeenLastCalledWith(25.5);

    // Out-of-bounds edit rejected
    onCommit.mockClear();
    fireEvent.focus(input);
    fireEvent.change(input, { target: { value: '500' } });
    fireEvent.blur(input);
    expect(onCommit).not.toHaveBeenCalled();

    // Keyboard ArrowUp + Shift fine precision (value prop is still 10)
    fireEvent.keyDown(input, { key: 'ArrowUp', shiftKey: true });
    expect(onCommit).toHaveBeenCalledTimes(1);

    // Drag scrub: zero commits during move, one commit on release
    onCommit.mockClear();
    onScrub.mockClear();
    onScrubCancel.mockClear();
    const handle = container.querySelector('[data-scrub-handle="x"]')!;
    fireEvent.pointerDown(handle, { pointerId: 1, button: 0, clientX: 100 });
    fireEvent.pointerMove(handle, { pointerId: 1, clientX: 120 }); // +5 steps
    expect(onScrub).toHaveBeenCalled();
    expect(onCommit).not.toHaveBeenCalled();
    fireEvent.pointerUp(handle, { pointerId: 1, clientX: 120 });
    expect(onCommit).toHaveBeenCalledTimes(1);

    // Escape cancels drag without committing
    onCommit.mockClear();
    onScrub.mockClear();
    onScrubCancel.mockClear();
    fireEvent.pointerDown(handle, { pointerId: 2, button: 0, clientX: 100 });
    fireEvent.pointerMove(handle, { pointerId: 2, clientX: 140 });
    expect(onScrub).toHaveBeenCalled();
    fireEvent.keyDown(window, { key: 'Escape' });
    expect(onScrubCancel).toHaveBeenCalledTimes(1);
    fireEvent.pointerUp(handle, { pointerId: 2, clientX: 140 });
    expect(onCommit).not.toHaveBeenCalled();

    // Net-zero drag calls onScrubCancel without committing
    onScrubCancel.mockClear();
    fireEvent.pointerDown(handle, { pointerId: 3, button: 0, clientX: 100 });
    fireEvent.pointerUp(handle, { pointerId: 3, clientX: 100 });
    expect(onScrubCancel).toHaveBeenCalledTimes(1);
    expect(onCommit).not.toHaveBeenCalled();

    // Window-tracked drag works even when pointermove/pointerup leave the handle
    onCommit.mockClear();
    onScrub.mockClear();
    onScrubCancel.mockClear();
    fireEvent.pointerDown(handle, { pointerId: 4, button: 0, buttons: 1, clientX: 100 });
    fireEvent.pointerMove(window, { pointerId: 4, buttons: 1, clientX: 120 }); // +5 steps
    expect(onScrub).toHaveBeenLastCalledWith(15);
    expect(onCommit).not.toHaveBeenCalled();
    fireEvent.pointerUp(window, { pointerId: 4, clientX: 120 });
    expect(onCommit).toHaveBeenCalledTimes(1);
    expect(onCommit).toHaveBeenCalledWith(15);

    // Mid-drag Shift fine precision accumulates relative delta without jumping back
    rerender(
      <ScrubNumberField
        axis="x"
        label="Position"
        value={15}
        min={0}
        max={100}
        step={1}
        dragPixelsPerStep={4}
        onScrub={onScrub}
        onScrubCancel={onScrubCancel}
        onCommit={onCommit}
      />,
    );
    onCommit.mockClear();
    onScrub.mockClear();
    fireEvent.pointerDown(handle, { pointerId: 5, button: 0, buttons: 1, clientX: 100 });
    fireEvent.pointerMove(window, { pointerId: 5, buttons: 1, clientX: 120 }); // 20
    fireEvent.pointerMove(window, { pointerId: 5, buttons: 1, shiftKey: true, clientX: 124 }); // +0.1
    expect(onScrub).toHaveBeenLastCalledWith(20.1);
    fireEvent.pointerUp(window, { pointerId: 5, clientX: 124 });
    expect(onCommit).toHaveBeenCalledWith(20.1);

    // Missed pointerup recovers when buttons drops to 0
    rerender(
      <ScrubNumberField
        axis="x"
        label="Position"
        value={20.1}
        min={0}
        max={100}
        step={1}
        dragPixelsPerStep={4}
        onScrub={onScrub}
        onScrubCancel={onScrubCancel}
        onCommit={onCommit}
      />,
    );
    onCommit.mockClear();
    onScrub.mockClear();
    fireEvent.pointerDown(handle, { pointerId: 6, button: 0, buttons: 1, clientX: 100 });
    fireEvent.pointerMove(window, { pointerId: 6, buttons: 1, clientX: 116 }); // +4
    fireEvent.pointerMove(window, { pointerId: 6, buttons: 0, clientX: 116 });
    expect(onCommit).toHaveBeenCalledTimes(1);
    expect(onCommit).toHaveBeenCalledWith(24.1);

    // Compatibility mousemove/mouseup fallback keeps scrubbing working if PointerEvents are dropped
    rerender(
      <ScrubNumberField
        axis="x"
        label="Position"
        value={24.1}
        min={0}
        max={100}
        step={1}
        dragPixelsPerStep={4}
        onScrub={onScrub}
        onScrubCancel={onScrubCancel}
        onCommit={onCommit}
      />,
    );
    onCommit.mockClear();
    onScrub.mockClear();
    fireEvent.mouseDown(handle, { button: 0, buttons: 1, clientX: 100 });
    fireEvent.mouseMove(window, { buttons: 1, clientX: 112 }); // +3 steps
    expect(onScrub).toHaveBeenLastCalledWith(27.1);
    expect(onCommit).not.toHaveBeenCalled();
    fireEvent.mouseUp(window, { button: 0, clientX: 112 });
    expect(onCommit).toHaveBeenCalledTimes(1);
    expect(onCommit).toHaveBeenCalledWith(27.1);

    // Right-clicking while dragging cancels the scrub, suppresses contextmenu, and does not commit
    rerender(
      <ScrubNumberField
        axis="x"
        label="Position"
        value={27.1}
        min={0}
        max={100}
        step={1}
        dragPixelsPerStep={4}
        onScrub={onScrub}
        onScrubCancel={onScrubCancel}
        onCommit={onCommit}
      />,
    );
    onCommit.mockClear();
    onScrub.mockClear();
    onScrubCancel.mockClear();
    fireEvent.pointerDown(handle, { pointerId: 7, button: 0, buttons: 1, clientX: 100 });
    fireEvent.pointerMove(window, { pointerId: 7, buttons: 1, clientX: 120 }); // +5 steps
    expect(onScrub).toHaveBeenLastCalledWith(32.1);
    fireEvent.mouseDown(window, { button: 2, buttons: 3, clientX: 120 });
    expect(onScrubCancel).toHaveBeenCalledTimes(1);
    // Windows sends contextmenu on release, which may come long after the press.
    await new Promise((resolve) => window.setTimeout(resolve, 550));
    fireEvent.mouseUp(window, { button: 2, buttons: 1 });
    const contextEvent = new MouseEvent('contextmenu', { bubbles: true, cancelable: true });
    window.dispatchEvent(contextEvent);
    expect(contextEvent.defaultPrevented).toBe(true);
    const laterEvent = new MouseEvent('contextmenu', { bubbles: true, cancelable: true });
    window.dispatchEvent(laterEvent);
    expect(laterEvent.defaultPrevented).toBe(false);
    fireEvent.pointerMove(window, { pointerId: 7, buttons: 1, clientX: 140 });
    fireEvent.pointerUp(window, { pointerId: 7, button: 0, clientX: 140 });
    expect(onCommit).not.toHaveBeenCalled();
    expect(input).toHaveValue('27.1');
  });

  it('live-updates while typing with onScrub, prevents Enter double-commit, and cancels on Escape without committing', () => {
    const onScrub = vi.fn();
    const onScrubCancel = vi.fn();
    const onCommit = vi.fn();

    const { rerender } = render(
      <ScrubNumberField
        label="Opacity"
        value={10}
        min={0}
        max={100}
        step={1}
        onScrub={onScrub}
        onScrubCancel={onScrubCancel}
        onCommit={onCommit}
      />,
    );

    const input = screen.getByLabelText('Opacity');
    fireEvent.focus(input);
    fireEvent.change(input, { target: { value: '25' } });
    expect(onScrub).toHaveBeenLastCalledWith(25);
    expect(onCommit).not.toHaveBeenCalled();

    // Enter commits once even though blur follows synchronously
    fireEvent.keyDown(input, { key: 'Enter' });
    expect(onCommit).toHaveBeenCalledTimes(1);
    expect(onCommit).toHaveBeenCalledWith(25);
    rerender(
      <ScrubNumberField
        label="Opacity"
        value={25}
        min={0}
        max={100}
        step={1}
        onScrub={onScrub}
        onScrubCancel={onScrubCancel}
        onCommit={onCommit}
      />,
    );

    // Escape cancels live preview and must not commit stale text on blur
    onScrub.mockClear();
    onScrubCancel.mockClear();
    onCommit.mockClear();
    fireEvent.focus(input);
    fireEvent.change(input, { target: { value: '40' } });
    expect(onScrub).toHaveBeenLastCalledWith(40);
    fireEvent.keyDown(input, { key: 'Escape' });
    expect(onScrubCancel).toHaveBeenCalledTimes(1);
    expect(onCommit).not.toHaveBeenCalled();

    // Reverting typed value back to original clears the transient preview without committing
    onScrub.mockClear();
    onScrubCancel.mockClear();
    onCommit.mockClear();
    fireEvent.focus(input);
    fireEvent.change(input, { target: { value: '30' } });
    fireEvent.change(input, { target: { value: '25' } });
    fireEvent.keyDown(input, { key: 'Enter' });
    expect(onScrubCancel).toHaveBeenCalledTimes(1);
    expect(onCommit).not.toHaveBeenCalled();
  });

  it('debounces live commits while typing when onScrub is omitted and cancels on Escape', () => {
    vi.useFakeTimers();
    try {
      const onCommit = vi.fn();
      render(
        <ScrubNumberField label="Order" value={1} min={0} max={100} step={1} onCommit={onCommit} />,
      );

      const input = screen.getByLabelText('Order');
      fireEvent.focus(input);
      fireEvent.change(input, { target: { value: '42' } });
      expect(onCommit).not.toHaveBeenCalled();

      act(() => {
        vi.advanceTimersByTime(260);
      });
      expect(onCommit).toHaveBeenCalledTimes(1);
      expect(onCommit).toHaveBeenCalledWith(42);
      expect(input).toHaveValue('42');

      onCommit.mockClear();
      fireEvent.change(input, { target: { value: '99' } });
      fireEvent.keyDown(input, { key: 'Escape' });
      act(() => {
        vi.advanceTimersByTime(300);
      });
      expect(onCommit).not.toHaveBeenCalled();
    } finally {
      vi.useRealTimers();
    }
  });

  it('suggests grid subdivisions and keeps typed axes within the vertex limit', () => {
    const onCommit = vi.fn().mockResolvedValue(true);
    const view = render(
      <StageGridMeshField value={undefined} disabled={false} onCommit={onCommit} />,
    );
    fireEvent.click(screen.getByRole('button', { name: 'Add Grid Mesh' }));
    expect(onCommit).toHaveBeenLastCalledWith({ columns: 8, rows: 8 });

    view.rerender(
      <StageGridMeshField value={{ columns: 8, rows: 255 }} disabled={false} onCommit={onCommit} />,
    );
    fireEvent.click(screen.getByRole('button', { name: '16 × 16' }));
    expect(onCommit).toHaveBeenLastCalledWith({ columns: 16, rows: 16 });

    onCommit.mockClear();
    const columns = screen.getByLabelText('Cols');
    fireEvent.focus(columns);
    fireEvent.change(columns, { target: { value: '255' } });
    fireEvent.blur(columns);
    // 255 × 255 would reach the primitive-restart index.
    expect(onCommit).not.toHaveBeenCalledWith({ columns: 255, rows: 255 });

    fireEvent.click(screen.getByRole('button', { name: 'Clear' }));
    expect(onCommit).toHaveBeenLastCalledWith(undefined);
  });

  it('starts group bounds once from the authored subtree', () => {
    const box = { x: 0, y: 0, width: 100, height: 50 };
    const group = {
      id: 'group',
      flatten: true,
      transform: { position: [900, 0, 0] as [number, number, number] },
      children: [
        {
          id: 'turned',
          bounds: box,
          transform: {
            position: [10, 20, 0] as [number, number, number],
            rotationDeg: [0, 0, 90] as [number, number, number],
          },
          children: [
            {
              id: 'nested',
              bounds: { x: -10, y: 0, width: 10, height: 10 },
              transform: { scale: [2, 1, 1] as [number, number, number] },
            },
          ],
        },
      ],
    };
    // The group's own transform is not part of its local frame.
    expect(canvasSubtreeBounds(group, null)).toEqual({ x: -40, y: 0, width: 50, height: 120 });
    expect(canvasSubtreeBounds({ id: 'empty', children: [{ id: 'child' }] }, null)).toBeNull();

    const onCommitLayering = vi.fn().mockResolvedValue(true);
    const inspector = (node: object) => (
      <StageTransformInspector
        node={node as never}
        space="canvas-2d"
        project={null}
        disabled={false}
        onCommitTransform={vi.fn()}
        onCommitLayering={onCommitLayering}
      />
    );
    const view = render(inspector(group));
    fireEvent.click(screen.getByRole('button', { name: '2D Layering' }));
    fireEvent.click(screen.getByRole('button', { name: 'Set from Children' }));
    expect(onCommitLayering).toHaveBeenLastCalledWith({
      flattenBounds: { x: -40, y: 0, width: 50, height: 120 },
    });
    // Later subtree edits never refit an explicit rectangle.
    onCommitLayering.mockClear();
    view.rerender(inspector({ ...group, flattenBounds: box, children: [] }));
    expect(screen.queryByRole('button', { name: 'Set from Children' })).toBeNull();
    expect(onCommitLayering).not.toHaveBeenCalled();
    fireEvent.click(screen.getByLabelText('Flatten'));
    expect(onCommitLayering).toHaveBeenLastCalledWith({
      flatten: undefined,
      flattenBounds: undefined,
      flattenMaterialApplication: undefined,
    });
  });

  it('renders 2D and 3D VecField axis inputs', () => {
    const onCommit = vi.fn();
    const { rerender } = render(
      <VecField label="Position" value={[1, 2, 3]} dimensions={2} onCommit={onCommit} />,
    );
    expect(screen.getByLabelText('Position X')).toHaveValue('1');
    expect(screen.getByLabelText('Position Y')).toHaveValue('2');
    expect(screen.queryByLabelText('Position Z')).not.toBeInTheDocument();

    rerender(<VecField label="Position" value={[1, 2, 3]} dimensions={3} onCommit={onCommit} />);
    expect(screen.getByLabelText('Position Z')).toHaveValue('3');
  });
});

describe('Progressive-disclosure Stage Node Inspector (#861)', () => {
  let rafQueue: Array<{ id: number; cb: FrameRequestCallback }> = [];
  let nextRafId = 1;

  const flushRaf = async () => {
    const callbacks = rafQueue.splice(0, rafQueue.length);
    for (const entry of callbacks) entry.cb(16);
    await Promise.resolve();
  };

  beforeEach(() => {
    useCommandStore.getState().resetCommandHistory();
    host.configure.mockClear();
    host.finish.mockClear();
    host.clear.mockClear();
    host.transientPatch.mockClear();
    host.transientClear.mockClear();
    host.transientCommitted.mockClear();
    rafQueue = [];
    nextRafId = 1;
    vi.stubGlobal('requestAnimationFrame', (cb: FrameRequestCallback) => {
      const id = nextRafId++;
      rafQueue.push({ id, cb });
      return id;
    });
    vi.stubGlobal('cancelAnimationFrame', (id: number) => {
      rafQueue = rafQueue.filter((entry) => entry.id !== id);
    });
  });

  afterEach(() => {
    cleanup();
    useCommandStore.getState().resetCommandHistory();
    vi.unstubAllGlobals();
  });

  it('renders only attached sections for empty Node / Camera / Light and gates + Add Attachment cleanly', async () => {
    const project = createAuthoringProject();
    project.layouts.hud = {
      id: 'hud',
      label: 'HUD Layout',
      data: defaultLayoutData('HUD Layout'),
    };
    project.stages.hall = {
      id: 'hall',
      label: 'Hall',
      data: {
        kind: 'stage',
        space: 'world-3d',
        nodes: [
          { id: 'empty-node' },
          { id: 'main-cam', camera: { projection: 'perspective-3d', fovDeg: 45 } },
          {
            id: 'orbit-cam',
            transform: { pivot: [0, 1, 0] },
            camera: { projection: 'perspective-3d', fovDeg: 45 },
          },
          { id: 'key-light', light: { kind: 'point', color: '#ffffff', intensity: 2, range: 10 } },
        ],
        outputs: [
          {
            camera: { compositionInstances: [], terminal: ['main-cam'] },
            target: { kind: 'viewport' },
          },
        ],
      },
    };
    admitNativeRendererCommandFixture(project);

    render(<StageEditor tab={tab} />);

    const inspector = screen.getByTestId('inspector');
    // Empty node: no Model, Input Regions, Drop Surface, Controller, Reactive Drivers, or Light
    fireEvent.click(screen.getByRole('button', { name: 'empty-node' }));
    expect(within(inspector).getByRole('button', { name: 'Transform' })).toBeInTheDocument();
    expect(within(inspector).queryByRole('button', { name: '3D Model' })).not.toBeInTheDocument();
    expect(
      within(inspector).queryByRole('button', { name: 'Input Regions' }),
    ).not.toBeInTheDocument();
    expect(
      within(inspector).queryByRole('button', { name: 'Drop Surface' }),
    ).not.toBeInTheDocument();
    expect(within(inspector).queryByRole('button', { name: 'Controller' })).not.toBeInTheDocument();
    expect(
      within(inspector).queryByRole('button', { name: 'Reactive Drivers' }),
    ).not.toBeInTheDocument();
    expect(within(inspector).queryByRole('button', { name: 'Light' })).not.toBeInTheDocument();
    expect(screen.getByLabelText('Billboard')).toBeInTheDocument();

    // Open + Add Attachment on empty world-3d node: canvas-2d-only attachments excluded, zero disabled items
    fireEvent.click(screen.getByRole('button', { name: 'Add Attachment' }));
    const menu = screen.getByRole('dialog', { name: 'Add attachment' });
    expect(within(menu).getByText('Common')).toBeInTheDocument();
    expect(within(menu).getByText('Advanced')).toBeInTheDocument();
    expect(within(menu).queryByRole('button', { name: 'Canvas Layout' })).not.toBeInTheDocument();
    expect(within(menu).queryByRole('button', { name: 'Flatten' })).not.toBeInTheDocument();
    // Only Audio Source stays disabled without an audio Asset; GPU attachments create starter Materials on demand.
    const disabledButtons = new Set([within(menu).getByRole('button', { name: /Audio Source/ })]);
    for (const btn of within(menu).getAllByRole('button'))
      if (disabledButtons.has(btn)) expect(btn).toBeDisabled();
      else expect(btn).toBeEnabled();

    // Add Layout Surface onto raw node -> auto-attaches plane mesh in one atomic commit
    fireEvent.click(within(menu).getByRole('button', { name: /Layout Surface/i }));
    fireEvent.click(await screen.findByRole('button', { name: /HUD Layout/i }));

    const readEmpty = () => useProjectStore.getState().admittedProject!.stages.hall!.data.nodes[0]!;
    await waitFor(() => {
      expect(readEmpty().layoutSurface?.layout.$ref.id).toBe('hud');
      expect(readEmpty().mesh).toEqual({ primitive: 'plane', size: [1, 1, 1] });
    });

    // Mesh remove button is disabled while Layout Surface requires it
    expect(screen.getByRole('button', { name: 'Remove Mesh' })).toBeDisabled();

    // Removing Layout Surface prompts for paired Plane Mesh cleanup and removes both atomically
    fireEvent.click(screen.getByRole('button', { name: 'Remove Layout Surface' }));
    fireEvent.click(
      await screen.findByRole('button', { name: 'Remove Layout Surface & Plane Mesh' }),
    );
    await waitFor(() => {
      expect(readEmpty().layoutSurface).toBeUndefined();
      expect(readEmpty().mesh).toBeUndefined();
    });
    // Single Undo restores both
    await act(async () => expect((await useCommandStore.getState().undoAsync()).ok).toBe(true));
    expect(readEmpty().layoutSurface?.layout.$ref.id).toBe('hud');
    expect(readEmpty().mesh?.primitive).toBe('plane');

    // Camera node: Billboard hidden, Remove Camera disabled (active output camera)
    fireEvent.click(screen.getByRole('button', { name: 'main-cam' }));
    expect(screen.queryByLabelText('Billboard')).not.toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Remove Camera' })).toBeDisabled();
    expect(screen.queryByRole('button', { name: 'Input Regions' })).not.toBeInTheDocument();

    // Only a Camera with a pivot warns that its view does not turn in place
    expect(screen.queryByText(/looks from its local origin/)).not.toBeInTheDocument();
    fireEvent.click(screen.getByRole('button', { name: 'orbit-cam' }));
    expect(screen.getByText(/looks from its local origin/)).toBeInTheDocument();

    // Light node: only Light section rendered
    fireEvent.click(screen.getByRole('button', { name: 'key-light' }));
    expect(screen.getByRole('button', { name: 'Light' })).toBeInTheDocument();
    expect(screen.queryByRole('button', { name: 'Camera' })).not.toBeInTheDocument();
    expect(screen.queryByRole('button', { name: 'Input Regions' })).not.toBeInTheDocument();
  });

  it('edits 2D Transform + 2D Layering, streams transient preview scrubs on drag, commits once on release, and cancels on Escape', async () => {
    const project = createAuthoringProject();
    project.stages.hall = {
      id: 'hall',
      label: 'Hall',
      data: {
        kind: 'stage',
        space: 'canvas-2d',
        nodes: [{ id: 'hero', transform: { position: [10, 20, 0] } }],
      },
    };
    admitNativeRendererCommandFixture(project);

    const { container } = render(<StageEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'hero' }));

    // 2D Transform fields visible; 2D Layering collapsed by default
    expect(screen.getByLabelText('Position X')).toHaveValue('10');
    expect(screen.getByLabelText('Position Y')).toHaveValue('20');
    expect(screen.queryByLabelText('Position Z')).not.toBeInTheDocument();
    expect(screen.getByLabelText('Rotation Z')).toHaveValue('0');
    expect(screen.getByRole('button', { name: '2D Layering' })).toHaveAttribute(
      'aria-expanded',
      'false',
    );

    const readNode = () => useProjectStore.getState().admittedProject!.stages.hall!.data.nodes[0]!;
    const patchSpy = vi.mocked(window.noveltea.nativeProjectPatch);
    patchSpy.mockClear();
    const historyBefore = useCommandStore.getState().history.entries.length;

    // Drag Position X handle -> transient scrub fires via rAF with 0 CommandBus commits during drag
    const xHandle = container.querySelector('[data-scrub-handle="x"]')!;
    fireEvent.pointerDown(xHandle, { pointerId: 10, button: 0, clientX: 100 });
    fireEvent.pointerMove(xHandle, { pointerId: 10, clientX: 120 }); // +5 steps * step(1) = 15
    await act(async () => {
      await flushRaf();
    });
    expect(host.transientPatch).toHaveBeenCalledTimes(1);
    expect(host.transientPatch.mock.calls[0]![0]).toMatchObject({
      nodePath: ['hero'],
      ops: [{ op: 'replace', path: '/transform/position', value: [15, 20, 0] }],
    });
    expect(patchSpy).not.toHaveBeenCalled();

    // Release -> commits single Undo entry
    fireEvent.pointerUp(xHandle, { pointerId: 10, clientX: 120 });
    await waitFor(() => expect(readNode().transform?.position).toEqual([15, 20, 0]));
    expect(patchSpy).toHaveBeenCalledTimes(1);
    expect(useCommandStore.getState().history.entries).toHaveLength(historyBefore + 1);

    // Drag then Escape -> cancels transient scrub with zero CommandBus commits
    host.transientClear.mockClear();
    patchSpy.mockClear();
    fireEvent.pointerDown(xHandle, { pointerId: 11, button: 0, clientX: 100 });
    fireEvent.pointerMove(xHandle, { pointerId: 11, clientX: 140 });
    await act(async () => {
      await flushRaf();
    });
    fireEvent.keyDown(window, { key: 'Escape' });
    expect(host.transientClear).toHaveBeenCalledTimes(1);
    fireEvent.pointerUp(xHandle, { pointerId: 11, clientX: 140 });
    expect(patchSpy).not.toHaveBeenCalled();
    expect(readNode().transform?.position).toEqual([15, 20, 0]);

    // Expand 2D Layering and edit plane + flatten
    fireEvent.click(screen.getByRole('button', { name: '2D Layering' }));
    fireEvent.change(screen.getByLabelText('Plane'), { target: { value: 'world-overlay' } });
    await waitFor(() => expect(readNode().plane).toBe('world-overlay'));
    fireEvent.click(screen.getByRole('switch', { name: 'Flatten' }));
    await waitFor(() => expect(readNode().flatten).toBe(true));

    // Painter Order now has a draggable label handle wired to transient scrub
    const orderInput = screen.getByLabelText('Painter Order');
    const orderHandle = orderInput.parentElement?.querySelector(
      '[data-scrub-handle="label"]',
    ) as HTMLElement;
    expect(orderHandle).toBeTruthy();
    host.transientPatch.mockClear();
    fireEvent.pointerDown(orderHandle, { pointerId: 12, button: 0, clientX: 100 });
    fireEvent.pointerMove(window, { pointerId: 12, clientX: 112 }); // +3
    await act(async () => {
      await flushRaf();
    });
    expect(host.transientPatch).toHaveBeenCalledWith(
      expect.objectContaining({
        nodePath: ['hero'],
        ops: [{ op: 'add', path: '/painterOrder', value: 3 }],
      }),
    );
    fireEvent.pointerUp(window, { pointerId: 12, clientX: 112 });
    await waitFor(() => expect(readNode().painterOrder).toBe(3));
  });

  it('renames inline from Node Header with external Room warning and toggles Visible / Anchor', async () => {
    const project = createAuthoringProject();
    project.stages.hall = {
      id: 'hall',
      label: 'Hall',
      data: {
        kind: 'stage',
        space: 'world-3d',
        nodes: [{ id: 'cam-a', camera: { projection: 'perspective-3d', fovDeg: 45 } }],
        outputs: [
          {
            camera: { compositionInstances: [], terminal: ['cam-a'] },
            target: { kind: 'viewport' },
          },
        ],
      },
    };
    project.rooms.foyer = {
      id: 'foyer',
      label: 'Foyer',
      data: {
        ...defaultRoomData('Foyer'),
        stages: [
          {
            slotId: 'main',
            stage: { $ref: { collection: 'stages', id: 'hall' } },
            camera: 'cam-a',
          },
        ],
      },
    };
    admitNativeRendererCommandFixture(project);

    render(<StageEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'cam-a' }));

    // Toggle Visible and Anchor
    fireEvent.click(screen.getByRole('switch', { name: 'Visible' }));
    await waitFor(() =>
      expect(useProjectStore.getState().admittedProject!.stages.hall!.data.nodes[0]?.visible).toBe(
        false,
      ),
    );
    fireEvent.click(screen.getByRole('button', { name: 'Anchor' }));
    await waitFor(() =>
      expect(useProjectStore.getState().admittedProject!.stages.hall!.data.nodes[0]?.anchor).toBe(
        true,
      ),
    );

    // Inline rename triggers external Room warning dialog; proceeding rewrites same-record output camera
    const idInput = screen.getByLabelText('Node ID');
    fireEvent.change(idInput, { target: { value: 'cam-b' } });
    fireEvent.keyDown(idInput, { key: 'Enter' });

    const dialog = await screen.findByRole('dialog');
    expect(within(dialog).getByText('Foyer')).toBeInTheDocument();
    expect(within(dialog).getByText('Camera')).toBeInTheDocument();
    fireEvent.click(within(dialog).getByRole('button', { name: 'Proceed anyway' }));

    await waitFor(() => {
      const data = useProjectStore.getState().admittedProject!.stages.hall!.data;
      expect(data.nodes[0]?.id).toBe('cam-b');
      expect(data.outputs?.[0]?.camera.terminal).toEqual(['cam-b']);
    });
  });

  it('lists, adds, retargets, disables and removes Ambient Motion Entries', async () => {
    const project = createAuthoringProject();
    const track = (id: string, property: 'position' | 'scale') => ({
      id,
      durationMs: 100,
      root: {
        type: 'keyframes' as const,
        durationMs: 100,
        target: ['prop'],
        property,
        frames: [{ timeMs: 0, value: [1, 1, 1] as [number, number, number] }],
      },
    });
    project.stages.hall = {
      id: 'hall',
      label: 'Hall',
      data: {
        kind: 'stage',
        space: 'canvas-2d',
        nodes: [{ id: 'prop', motion: [{ id: 'idle', track: { kind: 'inline', id: 'bob' } }] }],
        motionTracks: [track('bob', 'position'), track('sway', 'scale')],
      },
    };
    admitNativeRendererCommandFixture(project);
    render(<StageEditor tab={tab} />);
    const motion = () =>
      useProjectStore.getState().admittedProject!.stages.hall!.data.nodes[0]!.motion;
    fireEvent.click(screen.getByRole('button', { name: 'prop' }));

    fireEvent.change(await screen.findByLabelText('Motion Track of idle'), {
      target: { value: 'inline:sway' },
    });
    await waitFor(() =>
      expect(motion()).toEqual([{ id: 'idle', track: { kind: 'inline', id: 'sway' } }]),
    );
    fireEvent.click(screen.getByRole('button', { name: 'Add entry' }));
    await waitFor(() =>
      expect(motion()?.[1]).toEqual({ id: 'bob', track: { kind: 'inline', id: 'bob' } }),
    );
    fireEvent.click(screen.getByRole('switch', { name: 'Enable bob' }));
    await waitFor(() => expect(motion()?.[1]).toMatchObject({ enabled: false }));
    fireEvent.click(screen.getByRole('button', { name: 'Remove idle' }));
    await waitFor(() => expect(motion()?.map((entry) => entry.id)).toEqual(['bob']));
  });

  it('supports multi-select batch Show/Hide All, Group Under New Node with reference rewriting, and protected Delete Selected', async () => {
    const project = createAuthoringProject();
    project.stages.hall = {
      id: 'hall',
      label: 'Hall',
      data: {
        kind: 'stage',
        space: 'canvas-2d',
        nodes: [
          { id: 'cam', camera: { projection: 'canvas-2d' } },
          { id: 'alpha' },
          { id: 'beta' },
        ],
        outputs: [
          {
            camera: { compositionInstances: [], terminal: ['cam'] },
            target: { kind: 'viewport' },
          },
        ],
        motionTracks: [
          {
            id: 'move-alpha',
            durationMs: 100,
            root: {
              type: 'keyframes',
              durationMs: 100,
              target: ['alpha'],
              property: 'position',
              frames: [{ timeMs: 0, value: [0, 0, 0] }],
            },
          },
        ],
      },
    };
    admitNativeRendererCommandFixture(project);

    render(<StageEditor tab={tab} />);

    // Select cam + alpha -> Delete Selected must be disabled due to protected output camera
    fireEvent.click(screen.getByRole('button', { name: 'cam' }));
    fireEvent.click(screen.getByRole('button', { name: 'alpha' }), { shiftKey: true });
    expect(screen.getByText('2 nodes selected')).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Delete Selected' })).toBeDisabled();

    // Select alpha + beta -> Hide All, Show All, Group Under New Node (rewriting motionTrack target), Undo, Delete Selected
    fireEvent.click(screen.getByRole('button', { name: 'alpha' }));
    fireEvent.click(screen.getByRole('button', { name: 'beta' }), { shiftKey: true });
    expect(screen.getByRole('button', { name: 'Delete Selected' })).toBeEnabled();

    fireEvent.click(screen.getByRole('button', { name: 'Hide All' }));
    await waitFor(() => {
      const nodes = useProjectStore.getState().admittedProject!.stages.hall!.data.nodes;
      expect(nodes.find((n) => n.id === 'alpha')?.visible).toBe(false);
      expect(nodes.find((n) => n.id === 'beta')?.visible).toBe(false);
    });

    fireEvent.click(screen.getByRole('button', { name: 'Show All' }));
    await waitFor(() => {
      const nodes = useProjectStore.getState().admittedProject!.stages.hall!.data.nodes;
      expect(nodes.find((n) => n.id === 'alpha')?.visible).toBeUndefined();
      expect(nodes.find((n) => n.id === 'beta')?.visible).toBeUndefined();
    });

    fireEvent.click(screen.getByRole('button', { name: 'Group Under New Node' }));
    await waitFor(() => {
      const data = useProjectStore.getState().admittedProject!.stages.hall!.data;
      const group = data.nodes.find((n) => n.id === 'group');
      expect(group?.children?.map((c) => c.id)).toEqual(['alpha', 'beta']);
      const root = data.motionTracks?.[0]?.root;
      expect(root?.type === 'keyframes' ? root.target : null).toEqual(['group', 'alpha']);
    });

    // Single Undo restores ungrouped tree and original motionTrack target
    await act(async () => expect((await useCommandStore.getState().undoAsync()).ok).toBe(true));
    const afterUndo = useProjectStore.getState().admittedProject!.stages.hall!.data;
    expect(afterUndo.nodes.map((n) => n.id)).toEqual(['cam', 'alpha', 'beta']);
    const undoRoot = afterUndo.motionTracks?.[0]?.root;
    expect(undoRoot?.type === 'keyframes' ? undoRoot.target : null).toEqual(['alpha']);

    // Re-select alpha + beta and Delete Selected
    fireEvent.click(screen.getByRole('button', { name: 'alpha' }));
    fireEvent.click(screen.getByRole('button', { name: 'beta' }), { shiftKey: true });
    fireEvent.click(screen.getByRole('button', { name: 'Delete Selected' }));
    await waitFor(() => {
      expect(
        useProjectStore.getState().admittedProject!.stages.hall!.data.nodes.map((n) => n.id),
      ).toEqual(['cam']);
    });
  });
});
