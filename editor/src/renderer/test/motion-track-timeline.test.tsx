import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vite-plus/test';
import { act, fireEvent, render, screen, waitFor } from '@testing-library/react';
import { FocusedPreviewPlayhead } from '@/editors/stages/FocusedPreviewPlayhead';
import { MotionTrackTimeline } from '@/editors/stages/MotionTrackTimeline';
import { useCommandStore } from '@/commands/command-store';
import { useProjectStore } from '@/project/project-store';
import type { PreviewHostLease } from '@/preview/preview-host-pool';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { admitNativeRendererCommandFixture } from '../test-support/native-acknowledged-command-fixture';
import {
  addKeyframeAtTime,
  applyMultiKeyMove,
  computeGridStep,
  copyKeysFromTrack,
  createInlineTrack,
  deleteSelectedKeys,
  easingPresets,
  extractTrackLanes,
  initialFrameValue,
  editFrame,
  editSegment,
  minTrackDuration,
  mountInputs,
  normalizeTrack,
  pasteKeys,
  resizeTrackDuration,
  sampleKeyframeSegment,
  setKeyEasing,
  snapTime,
  updateMarker,
} from '@/editors/stages/motion-track-editing';

describe('canonical Motion Track edits', () => {
  it('preserves avatar keyframes, clip settings, and wait timing through timeline edits', () => {
    const track = normalizeTrack({
      ...createInlineTrack('reel', ['hero']),
      root: {
        type: 'parallel',
        durationMs: 400,
        children: [
          {
            type: 'sequence',
            durationMs: 400,
            children: [
              { type: 'wait', durationMs: 150 },
              {
                type: 'modelClip',
                target: ['hero'],
                durationMs: 250,
                clipAsset: { $ref: { collection: 'assets', id: 'walk' } },
                clip: 'Walk',
                layer: 2,
                fadeInMs: 100,
                layerMask: 'upper-body',
              },
            ],
          },
          {
            type: 'keyframes',
            durationMs: 400,
            target: ['hero'],
            property: 'characterExpression',
            expression: 'smile',
            frames: [
              { timeMs: 0, value: 0 },
              { timeMs: 400, value: 1 },
            ],
          },
          {
            type: 'keyframes',
            durationMs: 400,
            target: ['hero'],
            property: 'gazeEyeOffset',
            frames: [
              { timeMs: 0, value: [0, 0] },
              { timeMs: 400, value: [30, 5] },
            ],
          },
        ],
      },
    });
    const lanes = extractTrackLanes(track.root);
    expect(lanes.map(({ startOffsetMs, editable }) => [startOffsetMs, editable])).toEqual([
      [150, false],
      [0, true],
      [0, true],
    ]);
    expect(lanes[0]?.segment).toMatchObject({ layer: 2, fadeInMs: 100, layerMask: 'upper-body' });
    expect(lanes[1]?.label).toContain('characterExpression / smile');
    expect(normalizeTrack(track)).toEqual(track);
  });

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

  it('offers the animatable inputs of a mount and edits them as lanes', () => {
    const project = createAuthoringProject();
    project.compositions.lamp = {
      id: 'lamp',
      label: 'Lamp',
      data: {
        kind: 'composition',
        inputs: {
          glow: { type: 'number', default: 0.5 },
          tint: { type: 'color', default: '#ff000080' },
          on: { type: 'boolean', default: true },
        },
        nodes: [],
      },
    } as never;
    const nodes = [
      {
        id: 'mount',
        composition: { $ref: { collection: 'compositions', id: 'lamp' } },
        inputs: { glow: 0.75 },
      },
      { id: 'plain' },
    ] as never;
    expect(mountInputs(project, nodes, ['mount'])).toEqual([
      { name: 'glow', kind: 'number', value: 0.75 },
      { name: 'tint', kind: 'color', value: { r: 1, g: 0, b: 0, a: 128 / 255 } },
    ]);
    expect(mountInputs(project, nodes, ['plain'])).toEqual([]);
    expect(mountInputs(project, nodes, 'self')).toBeNull();

    const track = createInlineTrack('input', ['mount']);
    const lane = {
      ...track,
      root: {
        type: 'keyframes' as const,
        durationMs: 1000,
        target: ['mount'],
        property: 'compositionInput' as const,
        parameter: 'tint',
        frames: [
          { timeMs: 0, value: { r: 0, g: 0, b: 0, a: 1 } },
          { timeMs: 1000, value: { r: 1, g: 1, b: 1, a: 1 } },
        ],
      },
    };
    expect(normalizeTrack(lane)).toBeDefined();
    expect(() =>
      normalizeTrack({ ...lane, root: { ...lane.root, parameter: undefined } }),
    ).toThrow();
    // Colors only replace, and they blend in linear light like the runtime.
    expect(normalizeTrack({ ...lane, blend: 'additive' })).toMatchObject({ blend: 'replace' });
    expect(sampleKeyframeSegment(lane.root, 500)).toMatchObject({ r: expect.closeTo(0.7354, 3) });
    expect(extractTrackLanes(lane.root)[0]).toMatchObject({
      editable: true,
      label: 'mount · compositionInput / tint',
    });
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

  it('empties the root group only while the track has a marker', () => {
    const track = {
      ...createInlineTrack('cue', ['hero']),
      root: { type: 'parallel' as const, durationMs: 500, children: [] },
    };
    expect(() => normalizeTrack(track)).toThrow('requires a marker');
    const cue = normalizeTrack({ ...track, markers: [{ name: 'hit', timeMs: 400 }] });
    expect(cue).toMatchObject({ durationMs: 500, root: { type: 'parallel', children: [] } });
    expect(extractTrackLanes(cue.root)).toEqual([]);
    expect(() => normalizeTrack(updateMarker(cue, 0, null))).toThrow('requires a marker');
    expect(() =>
      normalizeTrack({ ...cue, root: { type: 'sequence', durationMs: 500, children: [cue.root] } }),
    ).toThrow();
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

describe('flat lane model and direct key editing', () => {
  it('extracts flat lanes, marks non-flat segments read-only, and samples with outgoing easing', () => {
    const nodes = [{ id: 'hero' }];
    const track = createInlineTrack('walk', ['hero']);
    track.root = {
      type: 'parallel',
      durationMs: 1000,
      children: [
        {
          type: 'keyframes',
          durationMs: 1000,
          target: ['hero'],
          property: 'position',
          frames: [
            { timeMs: 0, value: [0, 0, 0], easing: 'quadratic-in' },
            { timeMs: 1000, value: [100, 0, 0] },
          ],
        },
        {
          type: 'oscillate',
          durationMs: 800,
          target: ['hero'],
          kind: 'vertical',
          amplitude: 10,
          periodMs: 400,
        },
      ],
    };
    const lanes = extractTrackLanes(track.root, nodes);
    expect(lanes).toHaveLength(2);
    expect(lanes[0]).toMatchObject({ label: 'hero · position', editable: true, path: [0] });
    expect(lanes[1]).toMatchObject({
      label: 'hero · vertical oscillation',
      editable: false,
      treePath: [1],
    });
    if (lanes[0]!.segment.type !== 'keyframes') throw new Error('Expected keyframes');
    // quadratic-in at u=0.5 is 0.25 (outgoing easing from key 0).
    expect(sampleKeyframeSegment(lanes[0]!.segment, 500)).toEqual([25, 0, 0]);
    expect(sampleKeyframeSegment(lanes[0]!.segment, -50)).toEqual([0, 0, 0]);
    expect(sampleKeyframeSegment(lanes[0]!.segment, 1500)).toEqual([100, 0, 0]);

    const stepMs = computeGridStep(1000);
    expect(stepMs).toBe(250);
    expect(snapTime(244, { stepMs, candidates: [240], thresholdMs: 20 })).toBe(240);
    expect(snapTime(230, { stepMs, candidates: [500], thresholdMs: 20 })).toBe(250);
    expect(snapTime(237, { stepMs, candidates: [240], thresholdMs: 20, bypass: true })).toBe(237);
  });

  it('copies in track time and samples emission keys in linear light', () => {
    const track = createInlineTrack('glow', ['lamp']);
    const tint = {
      type: 'keyframes' as const,
      target: ['lamp'],
      property: 'stageParameter' as const,
      parameter: 'compositing.emission.tint',
      durationMs: 500,
      frames: [
        { timeMs: 0, value: [0, 0, 0] as [number, number, number] },
        { timeMs: 500, value: [1, 1, 1] as [number, number, number] },
      ],
    };
    track.root = { type: 'sequence', durationMs: 1000, children: [tint, tint] };
    const mid = sampleKeyframeSegment(tint, 250);
    expect(mid).toEqual(Array(3).fill(expect.closeTo(0.73536, 4)));
    const keys = copyKeysFromTrack(track, [
      { path: [0], timeMs: 0 },
      { path: [1], timeMs: 0 },
    ]);
    expect(keys.map((key) => key.relativeTimeMs)).toEqual([0, 500]);
    expect(pasteKeys(track, keys, 100).pasted).toEqual([
      { path: [0], timeMs: 100 },
      { path: [1], timeMs: 100 },
    ]);
    const later = copyKeysFromTrack(track, [{ path: [1], timeMs: 0 }]);
    expect(pasteKeys(track, later, 600).pasted).toEqual([{ path: [1], timeMs: 100 }]);
    expect(() => pasteKeys(track, later, 400)).toThrow();
  });

  it('supports atomic multi-key edits, copy/paste, easing, and safe duration resizing', () => {
    const track = createInlineTrack('move', ['hero']);
    track.durationMs = 1000;
    track.root = {
      type: 'keyframes',
      durationMs: 1000,
      target: ['hero'],
      property: 'position',
      frames: [
        { timeMs: 0, value: [0, 0, 0] },
        { timeMs: 500, value: [100, 0, 0] },
      ],
    };
    const withMid = addKeyframeAtTime(track, [], 250);
    if (withMid.root.type !== 'keyframes') throw new Error('Expected keyframes');
    expect(withMid.root.frames[1]).toEqual({ timeMs: 250, value: [50, 0, 0] });

    const eased = setKeyEasing(withMid, [], 250, 'cubic-out');
    if (eased.root.type !== 'keyframes') throw new Error('Expected keyframes');
    expect(eased.root.frames[1]?.easing).toBe('cubic-out');

    const moved = applyMultiKeyMove(
      eased,
      [
        { path: [], timeMs: 250 },
        { path: [], timeMs: 500 },
      ],
      100,
    );
    if (moved.root.type !== 'keyframes') throw new Error('Expected keyframes');
    expect(moved.root.frames.map((f) => f.timeMs)).toEqual([0, 350, 600]);
    expect(() => applyMultiKeyMove(moved, [{ path: [], timeMs: 350 }], -350)).toThrow(/occupied/);

    const copied = copyKeysFromTrack(moved, [
      { path: [], timeMs: 350 },
      { path: [], timeMs: 600 },
    ]);
    const pasted = pasteKeys(moved, copied, 700);
    if (pasted.track.root.type !== 'keyframes') throw new Error('Expected keyframes');
    expect(pasted.track.root.frames.map((f) => f.timeMs)).toEqual([0, 350, 600, 700, 950]);
    expect(() => pasteKeys(moved, copied, 350)).toThrow(/occupied/);

    expect(minTrackDuration(pasted.track)).toBe(950);
    expect(() => resizeTrackDuration(pasted.track, 800)).toThrow(/950/);
    expect(resizeTrackDuration(pasted.track, 1200).durationMs).toBe(1200);

    const deleted = deleteSelectedKeys(pasted.track, [{ path: [], timeMs: 700 }]);
    const deletedRoot = deleted.root;
    if (deletedRoot.type !== 'keyframes') throw new Error('Expected keyframes');
    expect(deletedRoot.frames.map((f) => f.timeMs)).toEqual([0, 350, 600, 950]);
    expect(() =>
      deleteSelectedKeys(
        deleted,
        deletedRoot.frames.map((f) => ({ path: [], timeMs: f.timeMs })),
      ),
    ).toThrow(/at least one/);
  });

  it('edits flat lanes directly, cancels gestures, resizes safely, and opens read-only segments in the tree', async () => {
    const project = createAuthoringProject();
    project.stages.hall = {
      id: 'hall',
      label: 'Hall',
      data: {
        kind: 'stage',
        space: 'canvas-2d',
        nodes: [{ id: 'hero' }],
        motionTracks: [
          {
            id: 'intro',
            durationMs: 1000,
            root: {
              type: 'parallel',
              durationMs: 1000,
              children: [
                {
                  type: 'keyframes',
                  durationMs: 1000,
                  target: ['hero'],
                  property: 'position',
                  frames: [
                    { timeMs: 0, value: [0, 0, 0] },
                    { timeMs: 1000, value: [100, 0, 0] },
                  ],
                },
                {
                  type: 'oscillate',
                  durationMs: 1000,
                  target: ['hero'],
                  kind: 'scale',
                  amplitude: 0.2,
                  periodMs: 500,
                },
              ],
            },
          },
        ],
      },
    };
    admitNativeRendererCommandFixture(project);
    const onError = vi.fn();
    function Harness() {
      const stage = useProjectStore((state) => state.admittedProject!.stages.hall!);
      return (
        <MotionTrackTimeline
          owner={{ collection: 'stages', id: 'hall' }}
          tracks={stage.data.motionTracks ?? []}
          nodes={stage.data.nodes}
          edit
          onError={onError}
        />
      );
    }
    render(<Harness />);
    expect(screen.getByRole('button', { name: 'Lanes' })).toHaveAttribute('aria-pressed', 'true');
    const lane = screen.getByRole('group', { name: 'Lane hero · position' });
    vi.spyOn(lane, 'getBoundingClientRect').mockReturnValue({ left: 0, width: 1000 } as DOMRect);

    // Double-click adds a keyframe with interpolated value (snapped to 500 ms).
    fireEvent.doubleClick(lane, { clientX: 490 });
    const track = () =>
      useProjectStore.getState().admittedProject!.stages.hall!.data.motionTracks![0]!;
    await waitFor(() => {
      expect(onError.mock.calls.filter((call) => call[0] !== null)).toEqual([]);
      const root = track().root;
      if (root.type !== 'parallel' || root.children[0]?.type !== 'keyframes') throw new Error();
      expect(root.children[0].frames).toEqual([
        { timeMs: 0, value: [0, 0, 0] },
        { timeMs: 500, value: [50, 0, 0] },
        { timeMs: 1000, value: [100, 0, 0] },
      ]);
    });

    // Change easing preset of the selected key from the lane toolbar.
    const easingSelect = screen.getByLabelText('Key easing');
    fireEvent.click(easingSelect);
    await userEvent
      .setup({ delay: null })
      .click(await screen.findByRole('option', { name: 'sine-out' }));
    await waitFor(() => {
      const root = track().root;
      if (root.type !== 'parallel' || root.children[0]?.type !== 'keyframes') throw new Error();
      expect(root.children[0].frames[1]?.easing).toBe('sine-out');
    });
    await waitFor(() => expect(screen.getByLabelText('Key easing')).not.toBeDisabled());

    // Cancel drag via Escape.
    const key500 = screen.getByRole('button', { name: 'hero · position keyframe 500 ms' });
    const entriesBefore = useCommandStore.getState().history.entries.length;
    fireEvent.pointerDown(key500, { button: 0, clientX: 500, pointerId: 1 });
    fireEvent.pointerMove(key500, { clientX: 250, pointerId: 1 });
    fireEvent.keyDown(key500, { key: 'Escape' });
    fireEvent.pointerUp(key500, { button: 0, clientX: 250, pointerId: 1 });
    expect(useCommandStore.getState().history.entries).toHaveLength(entriesBefore);

    // Drag with Alt bypasses snap and commits once.
    fireEvent.pointerDown(key500, { button: 0, clientX: 500, pointerId: 2 });
    fireEvent.pointerMove(key500, { clientX: 263, pointerId: 2, altKey: true });
    fireEvent.pointerUp(key500, { button: 0, clientX: 263, pointerId: 2, altKey: true });
    await waitFor(() => {
      const root = track().root;
      if (root.type !== 'parallel' || root.children[0]?.type !== 'keyframes') throw new Error();
      expect(root.children[0].frames[1]?.timeMs).toBe(263);
    });
    expect(useCommandStore.getState().history.entries).toHaveLength(entriesBefore + 1);
    await waitFor(() => expect(screen.getByLabelText('Key easing')).not.toBeDisabled());

    // Clicking an off-grid key only selects it.
    const key263 = screen.getByRole('button', { name: 'hero · position keyframe 263 ms' });
    const click = (key: HTMLElement, clientX: number, shiftKey = false) => {
      const pointer = { pointerId: 5, button: 0, clientX, shiftKey, detail: 1 };
      fireEvent.pointerDown(key, pointer);
      fireEvent.pointerUp(key, pointer);
      fireEvent.click(key, pointer);
    };
    click(key263, 263);
    const startKey = screen.getByRole('button', { name: 'hero · position keyframe 0 ms' });
    click(startKey, 0, true);
    expect(key263).toHaveAttribute('aria-pressed', 'true');
    expect(startKey).toHaveAttribute('aria-pressed', 'true');
    click(startKey, 0, true);
    expect(startKey).toHaveAttribute('aria-pressed', 'false');
    expect(useCommandStore.getState().history.entries).toHaveLength(entriesBefore + 1);

    // Cancel drag via concurrent working revision change.
    fireEvent.pointerDown(key263, { button: 0, clientX: 263, pointerId: 3 });
    fireEvent.pointerMove(key263, { clientX: 400, pointerId: 3 });
    act(() =>
      useCommandStore.setState({
        nativeWorkingRevision: useCommandStore.getState().nativeWorkingRevision! + 1,
      }),
    );
    fireEvent.pointerUp(key263, { button: 0, clientX: 400, pointerId: 3 });
    expect(useCommandStore.getState().history.entries).toHaveLength(entriesBefore + 1);

    // Read-only oscillate lane opens the segment tree focused on that segment.
    fireEvent.click(screen.getByRole('button', { name: 'Open in segment tree' }));
    expect(screen.getByRole('button', { name: 'Segment tree' })).toHaveAttribute(
      'aria-pressed',
      'true',
    );
    expect(document.querySelector('[data-focused-segment="true"]')).toBeInTheDocument();
  });
});
