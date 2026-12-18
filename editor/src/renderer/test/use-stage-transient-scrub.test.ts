// @vitest-environment jsdom
import { act, renderHook } from '@testing-library/react';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vite-plus/test';
import {
  useStageTransientScrub,
  type StageTransientScrubIdentity,
} from '@/preview/use-stage-transient-scrub';
import type { PreviewHostLease } from '@/preview/preview-host-pool';
import type {
  StageTransientClear,
  StageTransientPatch,
} from '../../shared/focused-preview-contracts';

function deferred<T = void>() {
  let resolve!: (value: T) => void;
  let reject!: (reason?: unknown) => void;
  const promise = new Promise<T>((res, rej) => {
    resolve = res;
    reject = rej;
  });
  return { promise, resolve, reject };
}

function createLease() {
  const apply = vi.fn<(patch: StageTransientPatch) => Promise<void>>().mockResolvedValue(undefined);
  const clear = vi.fn<(clear: StageTransientClear) => Promise<void>>().mockResolvedValue(undefined);
  const lease = {
    leaseId: 'stage-scrub-lease',
    send: (command: (controller: unknown) => Promise<unknown>) =>
      command({
        applyStageTransientPatch: apply,
        clearStageTransientPatch: clear,
      }),
  } as unknown as PreviewHostLease;
  return { lease, apply, clear };
}

const REV_1 = `sha256:${'1'.repeat(64)}`;
const REV_2 = `sha256:${'2'.repeat(64)}`;

const baseIdentity: StageTransientScrubIdentity = {
  projectInstanceId: 'proj-1',
  recordId: 'stage-main',
  revision: REV_1,
  generation: 7,
};

describe('useStageTransientScrub', () => {
  let rafQueue: Array<{ id: number; cb: FrameRequestCallback }> = [];
  let nextRafId = 1;

  const flushRaf = async () => {
    const callbacks = rafQueue.splice(0, rafQueue.length);
    for (const entry of callbacks) entry.cb(16);
    await Promise.resolve();
  };

  beforeEach(() => {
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
    vi.unstubAllGlobals();
  });

  it('coalesces rapid previewOps within one animation frame to the latest value with zero debounce', async () => {
    const { lease, apply, clear } = createLease();
    const { result } = renderHook(() =>
      useStageTransientScrub(lease, baseIdentity, ['hero', 'face']),
    );

    act(() => {
      result.current.previewOps([
        { op: 'add', path: '/model/expressionWeights', value: { happy: 0.2 } },
      ]);
      result.current.previewOps([
        { op: 'add', path: '/model/expressionWeights', value: { happy: 0.5 } },
      ]);
      result.current.previewOps([
        { op: 'add', path: '/model/expressionWeights', value: { happy: 0.9 } },
      ]);
    });

    expect(apply).not.toHaveBeenCalled();
    expect(rafQueue).toHaveLength(1);

    await act(async () => {
      await flushRaf();
    });

    expect(apply).toHaveBeenCalledTimes(1);
    expect(apply.mock.calls[0]![0]).toMatchObject({
      projectInstanceId: 'proj-1',
      recordId: 'stage-main',
      baseRevision: REV_1,
      generation: 7,
      nodePath: ['hero', 'face'],
      ops: [{ op: 'add', path: '/model/expressionWeights', value: { happy: 0.9 } }],
    });
    expect(clear).not.toHaveBeenCalled();
  });

  it('enforces 1-in-flight backpressure and flushes only the latest pending ops immediately upon settlement', async () => {
    const { lease, apply } = createLease();
    const first = deferred();
    const second = deferred();
    apply.mockImplementationOnce(() => first.promise).mockImplementationOnce(() => second.promise);

    const { result } = renderHook(() => useStageTransientScrub(lease, baseIdentity, ['light-key']));

    act(() => {
      result.current.previewOps([{ op: 'replace', path: '/light/intensity', value: 1.5 }]);
    });
    await act(async () => {
      await flushRaf();
    });
    expect(apply).toHaveBeenCalledTimes(1);
    const firstSeq = apply.mock.calls[0]![0].requestSeq;

    // Rapid updates while first send is in flight retain only the latest value.
    act(() => {
      result.current.previewOps([{ op: 'replace', path: '/light/intensity', value: 2.0 }]);
      result.current.previewOps([{ op: 'replace', path: '/light/intensity', value: 2.5 }]);
      result.current.previewOps([{ op: 'replace', path: '/light/intensity', value: 3.0 }]);
    });
    expect(apply).toHaveBeenCalledTimes(1);
    expect(rafQueue).toHaveLength(0);

    await act(async () => {
      first.resolve();
      await first.promise;
      await Promise.resolve();
    });

    expect(apply).toHaveBeenCalledTimes(2);
    expect(apply.mock.calls[1]![0].requestSeq).toBeGreaterThan(firstSeq);
    expect(apply.mock.calls[1]![0].ops).toEqual([
      { op: 'replace', path: '/light/intensity', value: 3.0 },
    ]);

    await act(async () => {
      second.resolve();
      await second.promise;
    });
  });

  it('keeps transient visual in place on markCommitted(true) and clears tracking without clear RPC when revision advances', async () => {
    const { lease, apply, clear } = createLease();
    const { result, rerender, unmount } = renderHook(
      ({ identity, nodePath }) => useStageTransientScrub(lease, identity, nodePath),
      {
        initialProps: {
          identity: baseIdentity,
          nodePath: ['avatar'] as readonly string[],
        },
      },
    );

    act(() => {
      result.current.previewOps([
        { op: 'add', path: '/model/morphWeights', value: { smile: 0.6 } },
      ]);
    });
    await act(async () => {
      await flushRaf();
    });
    expect(apply).toHaveBeenCalledTimes(1);

    // Queue another frame, then commit: pending frame is dropped, no eager clear sent.
    act(() => {
      result.current.previewOps([
        { op: 'add', path: '/model/morphWeights', value: { smile: 0.8 } },
      ]);
      result.current.markCommitted(true);
    });
    await act(async () => {
      await flushRaf();
    });
    expect(apply).toHaveBeenCalledTimes(1);
    expect(clear).not.toHaveBeenCalled();

    // Authoritative in-place commit lands with same generation, new revision.
    rerender({
      identity: { ...baseIdentity, revision: REV_2 },
      nodePath: ['avatar'],
    });
    expect(clear).not.toHaveBeenCalled();

    // Unmounting after authoritative supersession does not send a stale clear.
    unmount();
    expect(clear).not.toHaveBeenCalled();
  });

  it('sends clearStageTransientPatch on net-zero markCommitted(false) and on rejected commit cancel()', async () => {
    const { lease, apply, clear } = createLease();
    const { result } = renderHook(() => useStageTransientScrub(lease, baseIdentity, ['avatar']));

    // Net-zero before any dispatch is a no-op.
    act(() => {
      result.current.markCommitted(false);
    });
    expect(clear).not.toHaveBeenCalled();

    // Dispatch, then net-zero release -> sends clear.
    act(() => {
      result.current.previewOps([
        { op: 'add', path: '/model/morphWeights', value: { smile: 0.4 } },
      ]);
    });
    await act(async () => {
      await flushRaf();
    });
    const seq1 = apply.mock.calls[0]![0].requestSeq;

    act(() => {
      result.current.markCommitted(false);
    });
    expect(clear).toHaveBeenCalledTimes(1);
    expect(clear.mock.calls[0]![0]).toMatchObject({
      projectInstanceId: 'proj-1',
      recordId: 'stage-main',
      baseRevision: REV_1,
      generation: 7,
    });
    expect(clear.mock.calls[0]![0].requestSeq).toBeGreaterThan(seq1);

    // Dispatch, markCommitted(true), then commit rejects -> cancel() still clears WASM.
    act(() => {
      result.current.previewOps([
        { op: 'add', path: '/model/morphWeights', value: { smile: 0.7 } },
      ]);
    });
    await act(async () => {
      await flushRaf();
    });
    act(() => {
      result.current.markCommitted(true);
    });
    expect(clear).toHaveBeenCalledTimes(1);

    act(() => {
      result.current.cancel();
    });
    expect(clear).toHaveBeenCalledTimes(2);
  });

  it('automatically clears active transient patches on nodePath change, generation change, lease change, and unmount', async () => {
    const firstLease = createLease();
    const secondLease = createLease();
    const { result, rerender, unmount } = renderHook(
      ({ lease, identity, nodePath }) => useStageTransientScrub(lease, identity, nodePath),
      {
        initialProps: {
          lease: firstLease.lease,
          identity: baseIdentity,
          nodePath: ['avatar'] as readonly string[],
        },
      },
    );

    // 1. Selection / nodePath change
    act(() => {
      result.current.previewOps([
        { op: 'add', path: '/model/morphWeights', value: { smile: 0.3 } },
      ]);
    });
    await act(async () => {
      await flushRaf();
    });
    rerender({ lease: firstLease.lease, identity: baseIdentity, nodePath: ['other'] });
    expect(firstLease.clear).toHaveBeenCalledTimes(1);

    // 2. Generation change
    act(() => {
      result.current.previewOps([
        { op: 'add', path: '/model/morphWeights', value: { smile: 0.5 } },
      ]);
    });
    await act(async () => {
      await flushRaf();
    });
    rerender({
      lease: firstLease.lease,
      identity: { ...baseIdentity, generation: 8 },
      nodePath: ['other'],
    });
    expect(firstLease.clear).toHaveBeenCalledTimes(2);
    expect(firstLease.clear.mock.calls[1]![0].generation).toBe(7);

    // 3. Lease change
    act(() => {
      result.current.previewOps([
        { op: 'add', path: '/model/morphWeights', value: { smile: 0.6 } },
      ]);
    });
    await act(async () => {
      await flushRaf();
    });
    rerender({
      lease: secondLease.lease,
      identity: { ...baseIdentity, generation: 8 },
      nodePath: ['other'],
    });
    expect(firstLease.clear).toHaveBeenCalledTimes(3);

    // 4. Unmount
    act(() => {
      result.current.previewOps([
        { op: 'add', path: '/model/morphWeights', value: { smile: 0.8 } },
      ]);
    });
    await act(async () => {
      await flushRaf();
    });
    unmount();
    expect(secondLease.clear).toHaveBeenCalledTimes(1);
  });

  it('re-dispatches active drag ops onto R1 when prior 1.0 commit lands mid-drag (1.0 -> release -> immediate 0.5)', async () => {
    const { lease, apply, clear } = createLease();
    const { result, rerender } = renderHook(
      ({ identity }) => useStageTransientScrub(lease, identity, ['avatar']),
      {
        initialProps: { identity: baseIdentity },
      },
    );

    // 1. Drag to 1.0 on REV_1 and commit synchronously on release.
    act(() => {
      result.current.previewOps([
        { op: 'add', path: '/model/expressionWeights', value: { happy: 1.0 } },
      ]);
    });
    await act(async () => {
      await flushRaf();
    });
    act(() => {
      result.current.markCommitted(true);
    });
    expect(apply).toHaveBeenCalledTimes(1);

    // 2. Immediately begin dragging to 0.5 before REV_2 (the 1.0 commit) lands.
    act(() => {
      result.current.previewOps([
        { op: 'add', path: '/model/expressionWeights', value: { happy: 0.5 } },
      ]);
    });
    await act(async () => {
      await flushRaf();
    });
    expect(apply).toHaveBeenCalledTimes(2);
    expect(apply.mock.calls[1]![0]).toMatchObject({
      baseRevision: REV_1,
      generation: 7,
      ops: [{ op: 'add', path: '/model/expressionWeights', value: { happy: 0.5 } }],
    });

    // 3. REV_2 (the 1.0 commit) lands mid-drag: WASM clears m_committed.has_transient_patch,
    // so the hook must immediately re-dispatch 0.5 onto REV_2 without waiting for another rAF.
    rerender({
      identity: { ...baseIdentity, revision: REV_2 },
    });
    expect(clear).not.toHaveBeenCalled();
    expect(apply).toHaveBeenCalledTimes(3);
    expect(apply.mock.calls[2]![0]).toMatchObject({
      baseRevision: REV_2,
      generation: 7,
      ops: [{ op: 'add', path: '/model/expressionWeights', value: { happy: 0.5 } }],
    });

    // 4. Also re-dispatches when revision + generation both advance (full replacement commit).
    const REV_3 = `sha256:${'3'.repeat(64)}`;
    rerender({
      identity: { ...baseIdentity, revision: REV_3, generation: 8 },
    });
    expect(clear).not.toHaveBeenCalled();
    await act(async () => {});
    expect(apply).toHaveBeenCalledTimes(4);
    expect(apply.mock.calls[3]![0]).toMatchObject({
      baseRevision: REV_3,
      generation: 8,
      ops: [{ op: 'add', path: '/model/expressionWeights', value: { happy: 0.5 } }],
    });
  });

  it('flushes active drag ops onto the new revision on .finally() when a prior patch was in flight', async () => {
    const { lease, apply, clear } = createLease();
    const firstInFlight = deferred();
    apply.mockImplementationOnce(() => firstInFlight.promise).mockResolvedValue(undefined);

    const { result, rerender } = renderHook(
      ({ identity }) => useStageTransientScrub(lease, identity, ['avatar']),
      {
        initialProps: { identity: baseIdentity },
      },
    );

    // Drag to 0.5 while its REV_1 transient patch is still in flight.
    act(() => {
      result.current.previewOps([
        { op: 'add', path: '/model/expressionWeights', value: { happy: 0.5 } },
      ]);
    });
    await act(async () => {
      await flushRaf();
    });
    expect(apply).toHaveBeenCalledTimes(1);

    // REV_2 lands while the REV_1 transient patch is still in flight.
    rerender({
      identity: { ...baseIdentity, revision: REV_2 },
    });
    expect(apply).toHaveBeenCalledTimes(1);
    expect(clear).not.toHaveBeenCalled();

    // Once the in-flight REV_1 patch settles, .finally() immediately flushes 0.5 onto REV_2.
    await act(async () => {
      firstInFlight.resolve();
      await firstInFlight.promise;
      await Promise.resolve();
    });

    expect(apply).toHaveBeenCalledTimes(2);
    expect(apply.mock.calls[1]![0]).toMatchObject({
      baseRevision: REV_2,
      generation: 7,
      ops: [{ op: 'add', path: '/model/expressionWeights', value: { happy: 0.5 } }],
    });
    expect(clear).not.toHaveBeenCalled();
  });
});
