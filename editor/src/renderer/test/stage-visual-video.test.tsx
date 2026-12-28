// @vitest-environment jsdom
import { useState } from 'react';
import { act, cleanup, fireEvent, render, screen, waitFor } from '@testing-library/react';
import { afterEach, expect, it, vi } from 'vite-plus/test';
import { StageVisualInspector } from '@/editors/stages/inspector/StageVisualInspector';
import {
  StageVideoTransport,
  clampClipTimeMs,
  formatVideoFrameProgress,
  formatVideoTimestamp,
  nextVideoPreviewSampleSeq,
  stepVideoFrameMs,
} from '@/editors/stages/StageVideoTransport';
import { FocusedPreviewPlayhead } from '@/editors/stages/FocusedPreviewPlayhead';
import {
  createAnimationFromVideoAsset,
  promoteStageVideoNodeToAnimation,
} from '@/editors/stages/video-animation-promotion';
import { useCommandStore } from '@/commands/command-store';
import { useProjectStore } from '@/project/project-store';
import {
  authoringProjectSchema,
  createAuthoringProject,
} from '../../shared/project-schema/authoring-project';
import { assetDataFromImportMetadata } from '../../shared/project-schema/authoring-assets';
import type { PreviewHostLease } from '@/preview/preview-host-pool';
import { admitNativeRendererCommandFixture } from '../test-support/native-acknowledged-command-fixture';

vi.mock('react-i18next', () => ({
  useTranslation: () => ({
    t: (key: string, vars?: Record<string, unknown>) =>
      vars ? `${key}:${JSON.stringify(vars)}` : key,
  }),
}));
vi.mock('@/components/materials/MaterialApplicationEditor', () => ({
  MaterialApplicationEditor: () => null,
}));
afterEach(() => {
  cleanup();
  vi.restoreAllMocks();
});

function makeVideoProject() {
  const project = createAuthoringProject();
  project.assets.clip = {
    id: 'clip',
    label: 'Clip',
    data: {
      ...assetDataFromImportMetadata({
        kind: 'video',
        projectRelativePath: 'assets/video/clip.mp4',
        extension: '.mp4',
        mimeType: 'video/mp4',
        byteSize: 1024,
        contentHash: 'sha256:' + 'a'.repeat(64),
        originalName: 'clip.mp4',
        originalPath: '/tmp/clip.mp4',
        importedAt: '2026-12-22T00:00:00.000Z',
        imageMetadata: null,
      }),
      preview: { durationSeconds: 10 },
    },
  };
  return project;
}

it('chooses a Video Asset without an Animation and commits direct playback settings', async () => {
  const project = makeVideoProject();
  const onCommitPatch = vi.fn().mockResolvedValue(true);
  const props = {
    space: 'canvas-2d' as const,
    project,
    surfaces: [],
    disabled: false,
    canFocusRegions: false,
    onCommitPatch,
  };
  const view = render(<StageVisualInspector {...props} node={{ id: 'node' }} />);
  fireEvent.change(screen.getByLabelText('stageInspector.visual.sourceKind'), {
    target: { value: 'video' },
  });
  await waitFor(() => expect(onCommitPatch).toHaveBeenCalled());
  const visual = onCommitPatch.mock.calls[0][0].visual;
  expect(visual).toMatchObject({
    kind: 'video',
    video: { $ref: { id: 'clip' } },
    autoplay: true,
    loop: true,
  });
  view.rerender(<StageVisualInspector {...props} node={{ id: 'node', visual }} />);
  const end = screen.getByLabelText('stageInspector.visual.videoEnd');
  fireEvent.change(end, { target: { value: '375' } });
  fireEvent.blur(end);
  expect(onCommitPatch).toHaveBeenLastCalledWith({ visual: { ...visual, endMs: 375 } });
  const speed = screen.getByLabelText('stageInspector.visual.videoSpeed');
  fireEvent.focus(speed);
  fireEvent.change(speed, { target: { value: '0.5' } });
  fireEvent.blur(speed);
  expect(onCommitPatch).toHaveBeenLastCalledWith({ visual: { ...visual, speed: 0.5 } });
  fireEvent.click(screen.getByLabelText('stageInspector.visual.videoLoop'));
  expect(onCommitPatch).toHaveBeenLastCalledWith({ visual: { ...visual, loop: false } });
  expect(screen.getByText(/stageInspector\.visual\.videoTrimSummary/)).toBeTruthy();
});

it.each([
  ['canvas-2d', 'pan'],
  ['world-3d', 'spatial'],
] as const)('authors soundtrack settings for one %s placement', (space, mode) => {
  const project = makeVideoProject();
  const initial = {
    kind: 'video' as const,
    video: { $ref: { collection: 'assets' as const, id: 'clip' } },
    startMs: 0,
    endMs: null,
    autoplay: true,
    speed: 1,
    loop: true,
  };
  const commit = vi.fn().mockResolvedValue(true);
  const props = { space, project, surfaces: [], disabled: false, canFocusRegions: false };
  const view = render(
    <StageVisualInspector
      {...props}
      node={{ id: 'first', visual: initial }}
      onCommitPatch={commit}
    />,
  );
  const display = (audio: typeof initial) => {
    view.rerender(
      <StageVisualInspector
        {...props}
        node={{ id: 'first', visual: audio }}
        onCommitPatch={commit}
      />,
    );
  };
  expect(screen.getByRole('switch', { name: 'stageInspector.visual.enableAudio' })).toHaveAttribute(
    'aria-checked',
    'false',
  );
  expect(
    screen.getByRole('switch', { name: 'stageInspector.visual.spatializeAudio' }),
  ).toHaveAttribute('aria-checked', 'false');
  expect(screen.getByLabelText('stageInspector.visual.audioVolume')).toBeDisabled();
  fireEvent.click(screen.getByRole('switch', { name: 'stageInspector.visual.enableAudio' }));
  expect(commit).toHaveBeenLastCalledWith({ visual: { ...initial, audio: {} } });
  const enabled = commit.mock.lastCall![0].visual;
  display(enabled);
  const spatialize = screen.getByRole('switch', { name: 'stageInspector.visual.spatializeAudio' });
  expect(spatialize).toHaveAttribute('aria-checked', 'false');
  fireEvent.click(spatialize);
  expect(commit).toHaveBeenLastCalledWith({ visual: { ...initial, audio: { mode } } });
  display(commit.mock.lastCall![0].visual);
  const volume = screen.getByLabelText('stageInspector.visual.audioVolume');
  fireEvent.focus(volume);
  fireEvent.change(volume, { target: { value: '0.35' } });
  fireEvent.blur(volume);
  expect(commit).toHaveBeenLastCalledWith({
    visual: { ...initial, audio: { mode, volume: 0.35 } },
  });
  view.rerender(
    <StageVisualInspector
      {...props}
      node={{ id: 'second', visual: initial }}
      onCommitPatch={commit}
    />,
  );
  expect(screen.getByRole('switch', { name: 'stageInspector.visual.enableAudio' })).toHaveAttribute(
    'aria-checked',
    'false',
  );
});

it('previews selected video transport around trim boundaries and Play All without mutating authored settings', async () => {
  const project = makeVideoProject();
  const authoredVisual = {
    kind: 'video' as const,
    video: { $ref: { collection: 'assets' as const, id: 'clip' } },
    startMs: 1000,
    endMs: 4000,
    autoplay: false,
    speed: 0.5,
    loop: false,
    transparency: { mode: 'auto' as const },
    filtering: 'linear' as const,
  };
  const node = { id: 'clip-a', visual: authoredVisual };
  const sampleSpy = vi.fn().mockResolvedValue(undefined);
  const lease = {
    leaseId: 'stage-lease',
    send: (command: (controller: unknown) => Promise<unknown>) =>
      command({
        setFocusedPreviewSampleTime: sampleSpy,
        isFocusedControllerActive: () => false,
      }),
  } as unknown as PreviewHostLease;
  const videoPreparationStatus = vi.fn().mockResolvedValue({
    state: 'ready',
    endpointMs: 10000,
    displaySize: { width: 1280, height: 720 },
  });
  Object.defineProperty(window, 'noveltea', {
    configurable: true,
    value: {
      videoPreparationStatus,
      onVideoPreparationStatus: () => () => undefined,
    },
  });

  const onScrubStart = vi.fn();
  const view = render(
    <StageVideoTransport
      project={project}
      projectSessionId="session-1"
      selectedNode={node}
      selectedNodePath={['clip-a']}
      lease={lease}
      generation={5}
      onScrubStart={onScrubStart}
      onError={() => undefined}
    />,
  );

  // Mounting does not reset the Stage clock; shows compact frame + time readout with trim tooltip.
  expect(sampleSpy).not.toHaveBeenCalled();
  const progress = screen.getByLabelText('stageVideoTransport.clipTimeLabel');
  expect(progress.textContent).toBe(formatVideoFrameProgress(0, 3000));
  expect(progress.getAttribute('title')).toContain(formatVideoTimestamp(1000));
  expect(progress.getAttribute('title')).toContain(formatVideoTimestamp(4000));

  // Scrub inside the trimmed range targets only ['clip-a'].
  const scrubber = screen.getByLabelText('stageVideoTransport.scrub');
  fireEvent.change(scrubber, { target: { value: '1500' } });
  await waitFor(() =>
    expect(sampleSpy).toHaveBeenLastCalledWith(5, expect.any(Number), 1500, undefined, ['clip-a']),
  );
  expect(onScrubStart).toHaveBeenCalled();
  expect(progress.textContent).toBe(formatVideoFrameProgress(1500, 3000));
  expect(progress.getAttribute('title')).toContain(formatVideoTimestamp(2500));

  // Frame stepping forward and backward stays bounded inside the trimmed range.
  fireEvent.click(screen.getByLabelText('stageVideoTransport.stepForward'));
  await waitFor(() =>
    expect(sampleSpy).toHaveBeenLastCalledWith(
      5,
      expect.any(Number),
      stepVideoFrameMs(1500, 1, 3000),
      undefined,
      ['clip-a'],
    ),
  );
  fireEvent.click(screen.getByLabelText('stageVideoTransport.stepBack'));
  await waitFor(() =>
    expect(sampleSpy).toHaveBeenLastCalledWith(5, expect.any(Number), 1500, undefined, ['clip-a']),
  );

  // Tightening trim boundaries clamps the transport position without changing authored settings.
  view.rerender(
    <StageVideoTransport
      project={project}
      projectSessionId="session-1"
      selectedNode={{ id: 'clip-a', visual: { ...authoredVisual, startMs: 1000, endMs: 2000 } }}
      selectedNodePath={['clip-a']}
      lease={lease}
      generation={5}
      onScrubStart={onScrubStart}
      onError={() => undefined}
    />,
  );
  await waitFor(() =>
    expect(sampleSpy).toHaveBeenLastCalledWith(
      5,
      expect.any(Number),
      clampClipTimeMs(1500, 1000),
      undefined,
      ['clip-a'],
    ),
  );

  // Authored runtime settings remain untouched, and no encode was triggered.
  expect(authoredVisual).toEqual({
    kind: 'video',
    video: { $ref: { collection: 'assets', id: 'clip' } },
    startMs: 1000,
    endMs: 4000,
    autoplay: false,
    speed: 0.5,
    loop: false,
    transparency: { mode: 'auto' },
    filtering: 'linear',
  });
  for (const call of videoPreparationStatus.mock.calls) {
    expect(call[2]).toBe(false);
  }
});

it('keeps parked controlled position across remounts before duration loads and continues playing when Play is clicked', async () => {
  const project = makeVideoProject();
  // Remove cached durationSeconds so duration arrives asynchronously from videoPreparationStatus.
  delete project.assets.clip!.data.preview;
  const node = {
    id: 'clip-a',
    visual: {
      kind: 'video' as const,
      video: { $ref: { collection: 'assets' as const, id: 'clip' } },
      startMs: 0,
      endMs: null,
      autoplay: true,
      speed: 1,
      loop: false,
      transparency: { mode: 'auto' as const },
      filtering: 'linear' as const,
    },
  };
  const sampleSpy = vi.fn().mockResolvedValue(undefined);
  const lease = {
    leaseId: 'stage-lease',
    send: (command: (controller: unknown) => Promise<unknown>) =>
      command({
        setFocusedPreviewSampleTime: sampleSpy,
        isFocusedControllerActive: () => false,
      }),
  } as unknown as PreviewHostLease;
  let resolveStatus!: (value: { state: 'ready'; endpointMs: number }) => void;
  const videoPreparationStatus = vi.fn(
    () =>
      new Promise<{ state: 'ready'; endpointMs: number }>((resolve) => {
        resolveStatus = resolve;
      }),
  );
  Object.defineProperty(window, 'noveltea', {
    configurable: true,
    value: {
      videoPreparationStatus,
      onVideoPreparationStatus: () => () => undefined,
    },
  });

  function ControlledHarness() {
    const [pos, setPos] = useState(4500);
    return (
      <StageVideoTransport
        project={project}
        projectSessionId="session-1"
        selectedNode={node}
        selectedNodePath={['clip-a']}
        lease={lease}
        generation={5}
        positionMs={pos}
        onPositionChange={(next) => setPos(next)}
        onError={() => undefined}
      />
    );
  }

  render(<ControlledHarness />);
  const scrubber = screen.getByLabelText('stageVideoTransport.scrub') as HTMLInputElement;
  // Parked position > 1000 ms must not be clamped down to 1000 before endpointMs resolves.
  expect(scrubber.value).toBe('4500');
  expect(sampleSpy).not.toHaveBeenCalled();

  await act(async () => {
    resolveStatus({ state: 'ready', endpointMs: 20000 });
    await Promise.resolve();
  });
  expect(scrubber.value).toBe('4500');
  expect(sampleSpy).not.toHaveBeenCalled();

  // Clicking Play must keep playing across controlled position updates instead of pausing immediately.
  let rafCallback: FrameRequestCallback | null = null;
  const rafSpy = vi.spyOn(window, 'requestAnimationFrame').mockImplementation((cb) => {
    rafCallback = cb;
    return 1;
  });
  const cancelSpy = vi.spyOn(window, 'cancelAnimationFrame').mockImplementation(() => undefined);
  let now = 1000;
  const nowSpy = vi.spyOn(performance, 'now').mockImplementation(() => now);
  try {
    fireEvent.click(screen.getByRole('button', { name: 'stageVideoTransport.play' }));
    expect(screen.getByRole('button', { name: 'stageVideoTransport.pause' })).toBeInTheDocument();
    expect(rafCallback).not.toBeNull();
    act(() => {
      now = 1050;
      rafCallback?.(now);
    });
    expect(screen.getByRole('button', { name: 'stageVideoTransport.pause' })).toBeInTheDocument();
    expect(Number(scrubber.value)).toBeGreaterThan(4500);
    expect(sampleSpy).toHaveBeenLastCalledWith(5, expect.any(Number), 4550, undefined, ['clip-a']);
  } finally {
    rafSpy.mockRestore();
    cancelSpy.mockRestore();
    nowSpy.mockRestore();
  }
});

it('syncs the scrubber with Play All speed/loop and parks on the current frame when Pause is clicked', async () => {
  const project = makeVideoProject();
  const node = {
    id: 'clip-a',
    visual: {
      kind: 'video' as const,
      video: { $ref: { collection: 'assets' as const, id: 'clip' } },
      startMs: 0,
      endMs: 2000,
      autoplay: true,
      speed: 0.5,
      loop: true,
      transparency: { mode: 'auto' as const },
      filtering: 'linear' as const,
    },
  };
  const sampleSpy = vi.fn().mockResolvedValue(undefined);
  const lease = {
    leaseId: 'stage-lease',
    send: (command: (controller: unknown) => Promise<unknown>) =>
      command({
        setFocusedPreviewSampleTime: sampleSpy,
        isFocusedControllerActive: () => false,
      }),
  } as unknown as PreviewHostLease;
  Object.defineProperty(window, 'noveltea', {
    configurable: true,
    value: {
      videoPreparationStatus: vi.fn().mockResolvedValue({ state: 'ready', endpointMs: 10000 }),
      onVideoPreparationStatus: () => () => undefined,
    },
  });

  let rafCallback: FrameRequestCallback | null = null;
  const rafSpy = vi.spyOn(window, 'requestAnimationFrame').mockImplementation((cb) => {
    rafCallback = cb;
    return 1;
  });
  const cancelSpy = vi.spyOn(window, 'cancelAnimationFrame').mockImplementation(() => undefined);
  let now = 1000;
  const nowSpy = vi.spyOn(performance, 'now').mockImplementation(() => now);

  function PlayAllHarness() {
    const [playAllStartedAtMs, setPlayAllStartedAtMs] = useState<number | null>(1000);
    const [pos, setPos] = useState(0);
    return (
      <StageVideoTransport
        project={project}
        projectSessionId="session-1"
        selectedNode={node}
        selectedNodePath={['clip-a']}
        lease={lease}
        generation={5}
        positionMs={pos}
        playAllStartedAtMs={playAllStartedAtMs}
        onPositionChange={setPos}
        onScrubStart={() => setPlayAllStartedAtMs(null)}
        onError={() => undefined}
      />
    );
  }

  try {
    render(<PlayAllHarness />);
    const scrubber = screen.getByLabelText('stageVideoTransport.scrub') as HTMLInputElement;
    expect(screen.getByRole('button', { name: 'stageVideoTransport.pause' })).toBeInTheDocument();

    // 1000 ms elapsed at 0.5x speed -> 500 ms clip position, with zero extra preview seeks.
    act(() => {
      now = 2000;
      rafCallback?.(now);
    });
    expect(scrubber.value).toBe('500');
    expect(sampleSpy).not.toHaveBeenCalled();

    // Clicking Pause exits Play All and parks the video at 500 ms.
    fireEvent.click(screen.getByRole('button', { name: 'stageVideoTransport.pause' }));
    expect(screen.getByRole('button', { name: 'stageVideoTransport.play' })).toBeInTheDocument();
    expect(scrubber.value).toBe('500');
    expect(sampleSpy).toHaveBeenLastCalledWith(5, expect.any(Number), 500, undefined, ['clip-a']);
  } finally {
    rafSpy.mockRestore();
    cancelSpy.mockRestore();
    nowSpy.mockRestore();
  }
});

it('shares one monotonic sample request sequence between video scrubbing and the timeline playhead', async () => {
  const sampleSpy = vi.fn().mockResolvedValue(undefined);
  const lease = {
    leaseId: 'stage-lease',
    send: (command: (controller: unknown) => Promise<unknown>) =>
      command({
        setFocusedPreviewSampleTime: sampleSpy,
        isFocusedControllerActive: () => false,
      }),
  } as unknown as PreviewHostLease;
  const videoSeq = nextVideoPreviewSampleSeq();
  const view = render(
    <FocusedPreviewPlayhead
      lease={lease}
      generation={5}
      durationMs={2000}
      initialSampleTimeMs={0}
      onError={() => undefined}
    />,
  );
  await waitFor(() => expect(sampleSpy).toHaveBeenCalled());
  const initialTimelineSeq = sampleSpy.mock.calls.at(-1)![1] as number;
  expect(initialTimelineSeq).toBeGreaterThan(videoSeq);

  const afterTimelineVideoSeq = nextVideoPreviewSampleSeq();
  expect(afterTimelineVideoSeq).toBeGreaterThan(initialTimelineSeq);

  fireEvent.change(screen.getByRole('spinbutton'), { target: { value: '250' } });
  await waitFor(() => expect(sampleSpy).toHaveBeenLastCalledWith(5, expect.any(Number), 250));
  const scrubbedTimelineSeq = sampleSpy.mock.calls.at(-1)![1] as number;
  expect(scrubbedTimelineSeq).toBeGreaterThan(afterTimelineVideoSeq);

  view.unmount();
  // Unmounting with initialSampleTimeMs=0 releases back to 0 rather than live null.
  expect(sampleSpy).toHaveBeenLastCalledWith(5, expect.any(Number), 0);
});

it('creates Animation from Video Asset and promotes a Stage Node in one undoable edit preserving trims, transforms, sibling and zero encodes', async () => {
  const project = makeVideoProject();
  project.stages.hall = {
    id: 'hall',
    label: 'Hall',
    data: {
      kind: 'stage',
      space: 'canvas-2d',
      nodes: [
        {
          id: 'clip-a',
          transform: { position: [120, -40, 0], rotationDeg: [0, 0, 15], scale: [1.5, 1.5, 1] },
          bounds: { x: -320, y: -180, width: 640, height: 360 },
          visualOpacity: 0.85,
          visualColor: '#ffeecc',
          visual: {
            kind: 'video',
            video: { $ref: { collection: 'assets', id: 'clip' } },
            startMs: 1000,
            endMs: 4000,
            autoplay: false,
            speed: 0.5,
            loop: false,
            transparency: { mode: 'auto' },
            filtering: 'linear',
            audio: { volume: 0.4, mode: 'pan' },
          },
        },
        {
          id: 'clip-b',
          transform: { position: [-200, 50, 0] },
          visual: {
            kind: 'video',
            video: { $ref: { collection: 'assets', id: 'clip' } },
            startMs: 0,
            endMs: null,
            autoplay: true,
            speed: 1,
            loop: true,
            transparency: { mode: 'auto' },
            filtering: 'linear',
          },
        },
      ],
    },
  };

  admitNativeRendererCommandFixture(project);
  const videoPreparationStatus = vi.fn().mockResolvedValue({
    state: 'ready',
    endpointMs: 10000,
    displaySize: { width: 1280, height: 720 },
  });
  Object.defineProperty(window.noveltea, 'videoPreparationStatus', {
    configurable: true,
    value: videoPreparationStatus,
  });

  // 1. Asset-level Create Animation from Video.
  const fromAsset = await act(async () => createAnimationFromVideoAsset('clip'));
  expect(fromAsset.result.ok).toBe(true);
  expect(fromAsset.animationId).toBe('clip');
  const afterAsset = useProjectStore.getState().admittedProject!;
  expect(afterAsset.animations.clip?.data).toEqual({
    kind: 'animation',
    canvas: { width: 1280, height: 720 },
    defaultMotionId: 'default',
    motions: [
      {
        id: 'default',
        kind: 'video',
        video: { $ref: { collection: 'assets', id: 'clip' } },
        markers: [],
      },
    ],
  });

  // 2. Stage Node promotion: creates a distinct Animation and swaps ONLY clip-a's visual in one undoable edit.
  const rejected = await act(async () =>
    promoteStageVideoNodeToAnimation('stages', 'hall', ['clip-a']),
  );
  expect(rejected.result.ok).toBe(false);
  expect(rejected.result.diagnostics[0]?.message).toContain('Confirm discarding');
  const promoted = await act(async () =>
    promoteStageVideoNodeToAnimation('stages', 'hall', ['clip-a'], true),
  );
  expect(promoted.result.ok).toBe(true);
  expect(promoted.animationId).toBe('clip-2');

  const afterPromote = useProjectStore.getState().admittedProject!;
  expect(afterPromote.animations['clip-2']?.data).toEqual({
    kind: 'animation',
    canvas: { width: 1280, height: 720 },
    defaultMotionId: 'default',
    motions: [
      {
        id: 'default',
        kind: 'video',
        video: { $ref: { collection: 'assets', id: 'clip' } },
        sourceRange: { startMs: 1000, endMs: 4000 },
        markers: [],
      },
    ],
  });

  const promotedNode = afterPromote.stages.hall.data.nodes[0]!;
  expect(promotedNode.transform).toEqual({
    position: [120, -40, 0],
    rotationDeg: [0, 0, 15],
    scale: [1.5, 1.5, 1],
  });
  expect(promotedNode.bounds).toEqual({ x: -320, y: -180, width: 640, height: 360 });
  expect(promotedNode.visualOpacity).toBe(0.85);
  expect(promotedNode.visualColor).toBe('#ffeecc');
  expect(promotedNode.visual).toEqual({
    kind: 'animation',
    animation: { $ref: { collection: 'animations', id: 'clip-2' } },
    motionId: null,
    playback: {
      repeat: 'once',
      rate: 0.5,
      clock: 'gameplay',
      initialMarker: null,
    },
  });

  // Sibling placement remains completely unaffected.
  const siblingNode = afterPromote.stages.hall.data.nodes[1]!;
  expect(siblingNode.visual).toEqual({
    kind: 'video',
    video: { $ref: { collection: 'assets', id: 'clip' } },
    startMs: 0,
    endMs: null,
    autoplay: true,
    speed: 1,
    loop: true,
    transparency: { mode: 'auto' },
    filtering: 'linear',
  });

  // Reopen/schema round-trip preserves promoted Animation and both placements.
  const reopened = authoringProjectSchema.parse(JSON.parse(JSON.stringify(afterPromote)));
  expect(reopened.animations['clip-2']?.data.motions[0]).toMatchObject({
    kind: 'video',
    video: { $ref: { collection: 'assets', id: 'clip' } },
    sourceRange: { startMs: 1000, endMs: 4000 },
  });
  expect(reopened.stages.hall.data.nodes[0]?.visual).toEqual(promotedNode.visual);
  expect(reopened.stages.hall.data.nodes[1]?.visual).toEqual(siblingNode.visual);

  // Single-step Undo reverts BOTH the Animation creation AND the node visual swap.
  const undone = await act(async () => useCommandStore.getState().undoAsync());
  expect(undone.ok).toBe(true);
  const afterUndo = useProjectStore.getState().admittedProject!;
  expect(afterUndo.animations['clip-2']).toBeUndefined();
  expect(afterUndo.stages.hall.data.nodes[0]?.visual).toEqual({
    kind: 'video',
    video: { $ref: { collection: 'assets', id: 'clip' } },
    startMs: 1000,
    endMs: 4000,
    autoplay: false,
    speed: 0.5,
    loop: false,
    transparency: { mode: 'auto' },
    filtering: 'linear',
    audio: { volume: 0.4, mode: 'pan' },
  });
  expect(afterUndo.stages.hall.data.nodes[1]?.visual).toEqual(siblingNode.visual);

  // Single-step Redo restores BOTH the Animation AND the node visual swap.
  const redone = await act(async () => useCommandStore.getState().redoAsync());
  expect(redone.ok).toBe(true);
  const afterRedo = useProjectStore.getState().admittedProject!;
  expect(afterRedo.animations['clip-2']).toBeDefined();
  expect(afterRedo.stages.hall.data.nodes[0]?.visual).toEqual(promotedNode.visual);

  // Zero additional encodes: every metadata read passed prioritize = false.
  expect(videoPreparationStatus).toHaveBeenCalled();
  for (const call of videoPreparationStatus.mock.calls) {
    expect(call[2]).toBe(false);
  }
});

it('configures video transparency, external mask validation, and filtering without triggering encodes', async () => {
  const project = makeVideoProject();
  project.assets.mask_img = {
    id: 'mask_img',
    label: 'Mask Image',
    data: {
      ...assetDataFromImportMetadata({
        kind: 'image',
        projectRelativePath: 'assets/image/mask.png',
        extension: '.png',
        mimeType: 'image/png',
        byteSize: 256,
        contentHash: 'sha256:' + 'b'.repeat(64),
        originalName: 'mask.png',
        originalPath: '/tmp/mask.png',
        importedAt: '2026-12-22T00:00:00.000Z',
        imageMetadata: { width: 64, height: 64, hasAlpha: true, orientation: 1 },
      }),
    },
  };
  project.assets.short_mask_vid = {
    id: 'short_mask_vid',
    label: 'Short Mask Video',
    data: {
      ...assetDataFromImportMetadata({
        kind: 'video',
        projectRelativePath: 'assets/video/short-mask.mp4',
        extension: '.mp4',
        mimeType: 'video/mp4',
        byteSize: 512,
        contentHash: 'sha256:' + 'c'.repeat(64),
        originalName: 'short-mask.mp4',
        originalPath: '/tmp/short-mask.mp4',
        importedAt: '2026-12-22T00:00:00.000Z',
        imageMetadata: null,
      }),
      preview: { durationSeconds: 2 },
    },
  };
  const onCommitPatch = vi.fn().mockResolvedValue(true);
  const initialVisual = {
    kind: 'video' as const,
    video: { $ref: { collection: 'assets' as const, id: 'clip' } },
    startMs: 0,
    endMs: null,
    autoplay: true,
    speed: 1,
    loop: true,
    transparency: { mode: 'auto' as const },
    filtering: 'linear' as const,
  };
  const props = {
    space: 'canvas-2d' as const,
    project,
    surfaces: [],
    disabled: false,
    canFocusRegions: false,
    onCommitPatch,
  };
  const view = render(
    <StageVisualInspector {...props} node={{ id: 'node', visual: initialVisual }} />,
  );

  fireEvent.change(screen.getByLabelText('stageInspector.visual.videoTransparency'), {
    target: { value: 'opaque' },
  });
  expect(onCommitPatch).toHaveBeenLastCalledWith({
    visual: { ...initialVisual, transparency: { mode: 'opaque' } },
  });

  fireEvent.change(screen.getByLabelText('stageInspector.visual.videoTransparency'), {
    target: { value: 'external-mask' },
  });
  expect(onCommitPatch).toHaveBeenLastCalledWith({
    visual: {
      ...initialVisual,
      transparency: {
        mode: 'external-mask',
        mask: { $ref: { collection: 'assets', id: 'mask_img' } },
      },
    },
  });

  const mismatchedVisual = {
    ...initialVisual,
    transparency: {
      mode: 'external-mask' as const,
      mask: { $ref: { collection: 'assets' as const, id: 'short_mask_vid' } },
    },
  };
  view.rerender(
    <StageVisualInspector {...props} node={{ id: 'node', visual: mismatchedVisual }} />,
  );
  expect(screen.getByText(/does not match picture duration/)).toBeTruthy();

  fireEvent.change(screen.getByLabelText('stageInspector.visual.videoFiltering'), {
    target: { value: 'nearest' },
  });
  expect(onCommitPatch).toHaveBeenLastCalledWith({
    visual: { ...mismatchedVisual, filtering: 'nearest' },
  });
});
