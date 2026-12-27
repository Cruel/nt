import { describe, expect, it, vi } from 'vite-plus/test';
import { act, fireEvent, render, screen } from '@testing-library/react';
import { FocusedPreviewPlayhead } from '@/editors/stages/FocusedPreviewPlayhead';
import type { PreviewHostLease } from '@/preview/preview-host-pool';
import {
  createInlineTrack,
  easingPresets,
  initialFrameValue,
  editFrame,
  editSegment,
  normalizeTrack,
  updateMarker,
} from '@/editors/stages/motion-track-editing';

describe('canonical Motion Track edits', () => {
  it('accepts light hex colors and unclamped numeric channels but rejects mismatched value types', () => {
    const track = createInlineTrack('light', ['lamp']);
    const root = track.root;
    if (root.type !== 'keyframes') throw new Error('Expected keyframes');
    for (const property of ['lightColor', 'lightGroundColor'] as const) {
      expect(initialFrameValue(property)).toBe('#ffffff');
      expect(
        normalizeTrack({
          ...track,
          blend: 'additive',
          root: {
            ...root,
            property,
            frames: [{ timeMs: 0, value: '#808080' }],
          },
        }),
      ).toMatchObject({ blend: 'additive' });
      expect(() =>
        normalizeTrack({
          ...track,
          root: { ...root, property, frames: [{ timeMs: 0, value: 1 }] },
        }),
      ).toThrow();
    }
    for (const property of [
      'lightIntensity',
      'lightRange',
      'lightInnerConeAngle',
      'lightOuterConeAngle',
    ] as const) {
      expect(typeof initialFrameValue(property)).toBe('number');
      expect(
        normalizeTrack({
          ...track,
          root: { ...root, property, frames: [{ timeMs: 0, value: -10 }] },
        }),
      ).toBeDefined();
      expect(() =>
        normalizeTrack({
          ...track,
          root: { ...root, property, frames: [{ timeMs: 0, value: '#ffffff' }] },
        }),
      ).toThrow();
    }
  });

  it('distinguishes Model Node TRS lanes from their Stage owner and sibling nodes', () => {
    const track = createInlineTrack('move', ['hero']);
    const root = track.root;
    if (root.type !== 'keyframes') throw new Error('Expected keyframes');
    const door = { ...root, modelNode: 'door' };
    const handle = { ...root, modelNode: 'handle' };
    expect(
      normalizeTrack({
        ...track,
        root: { type: 'parallel', durationMs: root.durationMs, children: [root, door, handle] },
      }),
    ).toBeDefined();
    expect(() =>
      normalizeTrack({
        ...track,
        root: { type: 'parallel', durationMs: root.durationMs, children: [door, door] },
      }),
    ).toThrow(/overlapping/);
    expect(() =>
      normalizeTrack({
        ...track,
        root: { ...door, property: 'visible', frames: [{ timeMs: 0, value: true }] },
      }),
    ).toThrow(/Model Node lanes/);
  });

  it('requires a logical morph selector and scalar keyframes for Model morph lanes', () => {
    const track = createInlineTrack('expression', ['hero']);
    const root = track.root;
    if (root.type !== 'keyframes') throw new Error('Expected keyframes');
    const morph = {
      ...root,
      property: 'model-morph-weight' as const,
      modelMorph: 'smile',
      frames: [
        { timeMs: 0, value: 0 },
        { timeMs: root.durationMs, value: 4.5 },
      ],
    };
    expect(initialFrameValue('model-morph-weight')).toBe(0);
    expect(normalizeTrack({ ...track, root: morph })).toBeDefined();
    expect(normalizeTrack({ ...track, root: morph, blend: 'additive' })).toBeDefined();
    expect(() => normalizeTrack({ ...track, root: { ...morph, modelMorph: undefined } })).toThrow();
    expect(() => normalizeTrack({ ...track, root: { ...morph, modelNode: 'door' } })).toThrow();
    expect(() =>
      normalizeTrack({
        ...track,
        root: { ...morph, frames: [{ timeMs: 0, value: [0, 0, 0] }] },
      }),
    ).toThrow();
  });

  it('checks Stage parameter lanes and oscillation against their descriptors', () => {
    const track = createInlineTrack('effect', ['group']);
    const root = track.root;
    if (root.type !== 'keyframes') throw new Error('Expected keyframes');
    const lane = (
      parameter: string | undefined,
      value: number | [number, number] | [number, number, number],
    ) => ({
      ...track,
      root: {
        ...root,
        property: 'stageParameter' as const,
        parameter,
        frames: [{ timeMs: 0, value }],
      },
    });
    expect(normalizeTrack(lane('compositing.blurRadius', 12))).toBeDefined();
    expect(normalizeTrack(lane('deformation.sway.anchor', [0, 1]))).toBeDefined();
    expect(() => normalizeTrack(lane('compositing.blurRadius', 65))).toThrow(/range/);
    expect(
      normalizeTrack({ ...lane('compositing.blurRadius', -5), blend: 'additive' }),
    ).toMatchObject({ blend: 'additive' });
    expect(() => normalizeTrack(lane('compositing.blurRadius', [1, 1]))).toThrow();
    expect(() => normalizeTrack(lane('compositing.blendMode', 0))).toThrow();
    const tint = lane('compositing.emission.tint', [1, 0.5, 0]);
    expect(normalizeTrack(tint)).toBeDefined();
    // Color lanes only replace, so an additive track falls back.
    expect(normalizeTrack({ ...tint, blend: 'additive' })).toMatchObject({ blend: 'replace' });
    expect(() => normalizeTrack(lane('compositing.emission.tint', 1))).toThrow();
    expect(() => normalizeTrack(lane('compositing.emission.tint', [1, 0]))).toThrow();
    expect(() => normalizeTrack(lane('compositing.emission.tint', [1, 0, 2]))).toThrow(/range/);
    expect(normalizeTrack(lane('compositing.emission.strength', 64))).toBeDefined();
    expect(() => normalizeTrack(lane(undefined, 0))).toThrow();
    const wave = (parameter?: string) => ({
      ...track,
      root: {
        type: 'oscillate' as const,
        target: ['group'],
        kind: 'parameter' as const,
        amplitude: 2,
        periodMs: 1000,
        durationMs: root.durationMs,
        ...(parameter ? { parameter } : {}),
      },
    });
    expect(normalizeTrack(wave('deformation.sway.amplitude'))).toBeDefined();
    expect(() => normalizeTrack(wave('deformation.sway.anchor'))).toThrow();
    expect(() => normalizeTrack(wave('compositing.emission.tint'))).toThrow();
    expect(() => normalizeTrack(wave())).toThrow();
  });

  it('retimes a frame in sorted order and rejects collisions without mutating the track', () => {
    const track = createInlineTrack('move', ['hero']);
    const root = track.root;
    if (root.type !== 'keyframes') throw new Error('Expected keyframes');
    const frames = [...root.frames, { timeMs: 600, value: [1, 2, 0] as [number, number, number] }];
    const segment = { ...root, frames };
    expect(
      editFrame(segment, 1, { ...frames[1]!, timeMs: 200 }).frames.map((f) => f.timeMs),
    ).toEqual([0, 200]);
    expect(() => editFrame(segment, 1, { ...frames[1]!, timeMs: 0 })).toThrow();
    expect(segment.frames[1]?.timeMs).toBe(600);
  });

  it('forces replace blending on replace-only channels and derives group timing', () => {
    const track = createInlineTrack('move', ['hero']);
    const root = editSegment(track.root, [], () => ({
      type: 'keyframes',
      target: ['hero'],
      property: 'visible',
      durationMs: 100,
      frames: [{ timeMs: 0, value: true }],
    }));
    expect(
      normalizeTrack({
        ...track,
        blend: 'additive',
        root: {
          type: 'stagger',
          durationMs: 0,
          stepMs: 50,
          children: [root],
          targets: [['hero'], ['villain']],
        },
      }),
    ).toMatchObject({ blend: 'replace', durationMs: 150 });
  });

  it('rejects duplicate marker names and supports typed primitive payloads', () => {
    const track = createInlineTrack('move', ['hero']);
    const next = updateMarker(track, null, { name: 'hit', timeMs: 10, payload: true });
    expect(next.markers).toEqual([{ name: 'hit', timeMs: 10, payload: true }]);
    expect(() => updateMarker(next, null, { name: 'hit', timeMs: 20 })).toThrow();
    expect(updateMarker(next, 0, null).markers).toEqual([]);
  });

  it('accepts every preset easing and bounded Bezier control points, but rejects overlapping writers', () => {
    const track = createInlineTrack('move', ['hero']);
    const root = track.root;
    if (root.type !== 'keyframes') throw new Error('Expected keyframes');
    expect(easingPresets).toHaveLength(31);
    for (const easing of [...easingPresets, { x1: 0, y1: -1, x2: 1, y2: 2 }]) {
      expect(
        normalizeTrack({
          ...track,
          root: { ...root, frames: [{ timeMs: 0, value: [0, 0, 0], easing }] },
        }),
      ).toBeDefined();
    }
    expect(() =>
      normalizeTrack({
        ...track,
        root: {
          ...root,
          frames: [{ timeMs: 0, value: [0, 0, 0], easing: { x1: -1, y1: 0, x2: 1, y2: 1 } }],
        },
      }),
    ).toThrow();
    expect(() =>
      normalizeTrack({
        ...track,
        root: { type: 'parallel', durationMs: 1000, children: [root, root] },
      }),
    ).toThrow(/overlapping/);
  });
});

describe('resident timeline transport', () => {
  it('plays, pauses, loops, coalesces scrubs, and clears the resident clock on exit', () => {
    let now = 0;
    let nextFrame = 0;
    const frames = new Map<number, FrameRequestCallback>();
    const clock = vi.spyOn(performance, 'now').mockImplementation(() => now);
    const request = vi.spyOn(globalThis, 'requestAnimationFrame').mockImplementation((callback) => {
      frames.set(++nextFrame, callback);
      return nextFrame;
    });
    const cancel = vi.spyOn(globalThis, 'cancelAnimationFrame').mockImplementation((id) => {
      frames.delete(id);
    });
    const advance = (ms: number) => {
      now += ms;
      const pending = [...frames];
      act(() => {
        for (const [id, callback] of pending) {
          if (frames.delete(id)) callback(now);
        }
      });
    };
    const sample = vi.fn().mockResolvedValue(undefined);
    const lease = {
      send: (action: (controller: unknown) => Promise<unknown>) =>
        action({ setFocusedPreviewSampleTime: sample, isFocusedControllerActive: () => false }),
    } as unknown as PreviewHostLease;
    const error = vi.fn();
    const view = render(
      <FocusedPreviewPlayhead lease={lease} generation={7} durationMs={80} onError={error} />,
    );
    try {
      advance(0);
      expect(sample).toHaveBeenCalledWith(7, expect.any(Number), null);
      fireEvent.click(screen.getByRole('button', { name: 'Loop' }));
      fireEvent.click(screen.getByRole('button', { name: 'Play' }));
      for (let i = 0; i < 8; i++) advance(16);
      const numericSamples = sample.mock.calls
        .filter((call) => typeof call[2] === 'number')
        .map((call) => call[2]);
      expect(numericSamples.length).toBeGreaterThan(2);
      expect(numericSamples.every((value) => value >= 0 && value < 80)).toBe(true);
      expect(numericSamples.some((value, i) => i > 0 && value < numericSamples[i - 1]!)).toBe(true);
      fireEvent.click(screen.getByRole('button', { name: 'Pause' }));
      expect(screen.getByRole('button', { name: 'Play' })).toBeInTheDocument();
      advance(16);
      const pausedCount = sample.mock.calls.length;
      advance(16);
      expect(sample.mock.calls).toHaveLength(pausedCount);
      const input = screen.getByRole('spinbutton');
      act(() => {
        fireEvent.change(input, { target: { value: '20' } });
        fireEvent.change(input, { target: { value: '40' } });
      });
      advance(16);
      expect(sample.mock.calls.at(-1)).toEqual([7, expect.any(Number), 40]);
      expect(sample.mock.calls).toHaveLength(pausedCount + 1);
      const seqs = sample.mock.calls.map((call) => call[1] as number);
      expect(seqs.every((seq, i) => i === 0 || seq > seqs[i - 1]!)).toBe(true);
      // A new document repeats the sample, unless another control owns the clock.
      const playhead = (generation: number, holdReplay: boolean) => (
        <FocusedPreviewPlayhead
          lease={lease}
          generation={generation}
          durationMs={80}
          holdReplay={holdReplay}
          onError={error}
        />
      );
      view.rerender(playhead(8, true));
      advance(16);
      expect(sample.mock.calls).toHaveLength(pausedCount + 1);
      view.rerender(playhead(9, false));
      advance(16);
      expect(sample.mock.calls.at(-1)).toEqual([9, expect.any(Number), 40]);
      view.unmount();
      expect(sample.mock.calls.at(-1)).toEqual([9, expect.any(Number), null]);
      expect(error).not.toHaveBeenCalled();
    } finally {
      view.unmount();
      clock.mockRestore();
      request.mockRestore();
      cancel.mockRestore();
    }
  });
});
