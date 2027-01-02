import {
  admitNativeRendererCommandFixture,
  holdFirstNativeProjectPatch,
} from '../test-support/native-acknowledged-command-fixture';
import { beforeEach, describe, expect, it, vi } from 'vite-plus/test';
import { act, fireEvent, render, screen, waitFor, within } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { AssetEditor } from '@/editors/assets/AssetEditor';
import { useCommandStore } from '@/commands/command-store';
import { useProjectStore } from '@/project/project-store';
import type { WorkbenchTab } from '@/workbench/workbench-types';
import {
  captureWorkbenchTabState,
  clearWorkbenchTabStates,
  restoreSerializedWorkbenchTabStates,
  serializeWorkbenchTabStates,
} from '@/workbench/workbench-tab-state';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { defaultCharacterData } from '../../shared/project-schema/authoring-characters';
import { assetAttachmentPatches } from '../../shared/project-schema/authoring-asset-attachments';
import { PROJECT_ORIGINAL_ASSET_MAX_BYTES } from '../../shared/project-original-asset';

vi.mock('@/preview/DerivedPreviewPane', () => ({
  DerivedPreviewPane: ({
    root,
    inputs,
  }: {
    root?: { kind: string; recordId: string };
    inputs?: Record<string, unknown>;
  }) => (
    <div
      data-testid="audition-derived-preview"
      data-preview-kind={root?.kind ?? 'legacy'}
      data-record-id={root?.recordId ?? ''}
      data-inputs={JSON.stringify(inputs)}
    />
  ),
}));

const tab: WorkbenchTab = {
  id: 'tab:asset-detail:assets:logo',
  title: 'Logo',
  editorType: 'asset-detail',
  resource: {
    kind: 'record',
    stableId: 'record:assets:logo',
    collection: 'assets',
    entityId: 'logo',
  },
};

function project() {
  const next = createAuthoringProject();
  next.assets.logo = {
    id: 'logo',
    label: 'Logo',
    data: {
      kind: 'image',
      source: { type: 'project-file', path: 'assets/images/logo.png' },
      aliases: [],
      extension: '.png',
      contentHash: `sha256:${'a'.repeat(64)}`,
      byteSize: 123,
      imageMetadata: { width: 256, height: 256, hasAlpha: true, orientation: 1 },
    },
  };
  return next;
}

beforeEach(() => {
  clearWorkbenchTabStates();
  useCommandStore.getState().resetCommandHistory();
  useProjectStore.getState().clearProject();
  vi.mocked(window.noveltea.resolveProjectOriginalAssetUrl).mockResolvedValue({
    ok: true,
    url: 'noveltea-asset://source/session/logo',
    contentHash: `sha256:${'0'.repeat(64)}`,
    byteSize: 1,
  });
  vi.mocked(window.noveltea.inspectProjectAssetMetadata).mockClear();
  vi.mocked(window.noveltea.inspectProjectAssetMetadata).mockResolvedValue({
    ok: true,
    status: 'ready',
    kind: 'image',
    contentHash: `sha256:${'a'.repeat(64)}`,
    groups: [],
  });
});

describe('AssetEditor', () => {
  it('requests video priority and preserves the source after preparation failure', async () => {
    const document = project();
    document.assets.logo!.data = {
      ...document.assets.logo!.data,
      kind: 'video',
      source: { type: 'project-file', path: 'assets/video/shot.mov' },
      imageMetadata: null,
    };
    const status = vi.mocked(window.noveltea.videoPreparationStatus);
    status.mockResolvedValueOnce({ state: 'failed', message: 'Encoded output exceeds 128 MiB.' });
    admitNativeRendererCommandFixture(document);
    render(<AssetEditor tab={tab} />);
    expect(await screen.findByText(/Encoded output exceeds 128 MiB/)).toBeVisible();
    expect(status).toHaveBeenCalledWith(expect.any(String), 'logo', true);
    expect(screen.getByText('assets/video/shot.mov', { selector: 'p' })).toBeVisible();
  });

  it('authors Video Playback Markers, per-variant overrides, and surfaces timeline diagnostics', async () => {
    const document = project();
    document.localization.locales.pt = { supported: true, parentLocale: null, fontStack: null };
    document.assets.logo!.data = {
      ...document.assets.logo!.data,
      kind: 'video',
      source: { type: 'project-file', path: 'assets/video/shot.mov' },
      imageMetadata: null,
      videoMarkers: [{ id: 'late-cue', timeMs: 5000 }],
    };
    const status = vi.mocked(window.noveltea.videoPreparationStatus);
    status.mockResolvedValue({
      state: 'ready',
      width: 1280,
      height: 720,
      endpointMs: 2000,
    });
    admitNativeRendererCommandFixture(document);
    render(<AssetEditor tab={tab} />);

    expect(screen.getByRole('button', { name: 'Replace Source' })).toBeVisible();
    expect(await screen.findByTestId('video-timeline-diagnostics')).toHaveTextContent(
      /late-cue.*exceeds Video Asset 'logo' duration \(2000 ms\)/,
    );

    fireEvent.change(screen.getByLabelText('Marker name'), { target: { value: 'beat-1' } });
    fireEvent.change(screen.getByLabelText('Time (ms)'), { target: { value: '750' } });
    fireEvent.click(screen.getByRole('button', { name: 'Add Marker' }));
    await waitFor(() =>
      expect(
        (useProjectStore.getState().document as typeof document).assets.logo.data.videoMarkers,
      ).toEqual([
        { id: 'beat-1', timeMs: 750 },
        { id: 'late-cue', timeMs: 5000 },
      ]),
    );

    const user = userEvent.setup();
    const variant = within(screen.getByTestId('video-markers-inspector')).getByRole('combobox');
    await user.click(variant);
    await user.click(await screen.findByRole('option', { name: 'pt' }));
    const inherited = await screen.findByLabelText('pt beat-1 Time (ms)');
    await user.click(inherited);
    await user.tab();
    const overrides = () =>
      (useProjectStore.getState().document as typeof document).assets.logo.data
        .videoMarkerOverrides;
    expect(overrides()).toBeUndefined();
    fireEvent.change(inherited, { target: { value: '625' } });
    fireEvent.blur(inherited);
    await waitFor(() =>
      expect(overrides()).toEqual([{ locale: 'pt', markers: [{ id: 'beat-1', timeMs: 625 }] }]),
    );
    await user.click(variant);
    await user.click(await screen.findByRole('option', { name: 'Base source' }));
    const lateRow = screen.getByTestId('video-marker-row-late-cue');
    fireEvent.click(within(lateRow).getByRole('button', { name: 'Remove' }));
    await waitFor(() =>
      expect(screen.queryByTestId('video-timeline-diagnostics')).not.toBeInTheDocument(),
    );
    await user.click(
      within(screen.getByTestId('video-marker-row-beat-1')).getByRole('button', { name: 'Remove' }),
    );
    expect(await screen.findByTestId('video-timeline-diagnostics')).toHaveTextContent(
      /no matching base/,
    );
    await user.click(variant);
    await user.click(await screen.findByRole('option', { name: 'pt' }));
    await user.click(
      within(await screen.findByTestId('video-marker-overrides-pt')).getByRole('button', {
        name: 'Reset',
      }),
    );
    await waitFor(() => expect(overrides()).toBeUndefined());
    expect(screen.queryByTestId('video-timeline-diagnostics')).not.toBeInTheDocument();
  });
  it.each([
    { label: 'creates the first working Viseme Track', hasSidecar: false },
    {
      label: 'regenerates the working Viseme Track without changing stale reveal timing',
      hasSidecar: true,
    },
  ])('$label', async ({ hasSidecar }) => {
    const document = project();
    const recording = { fingerprint: `xxh3-128:${'a'.repeat(32)}`, durationMs: 1000 };
    const contentHash = `sha256:${'a'.repeat(64)}` as const;
    document.assets.logo!.data = {
      ...document.assets.logo!.data,
      kind: 'audio',
      source: { type: 'project-file', path: 'assets/audio/voice.flac' },
      imageMetadata: null,
      ...(hasSidecar ? { speechSidecar: true } : {}),
    };
    const locked = { timeMs: 120, weights: { PP: 1 }, locked: true as const };
    const staleReveal = {
      dialogue: 'intro',
      line: 'hello',
      voiceCue: 'voice',
      textLocale: 'en',
      displayFingerprint: `xxh3-128:${'b'.repeat(32)}`,
      spokenFingerprint: `xxh3-128:${'c'.repeat(32)}`,
      recording: { fingerprint: `xxh3-128:${'d'.repeat(32)}`, durationMs: 1000 },
      markers: [
        { timeMs: 0, grapheme: 0 },
        { timeMs: 1000, grapheme: 4 },
      ],
    };
    document.speech = hasSidecar
      ? {
          logo: {
            recording,
            revealTimingTracks: [staleReveal],
            visemeTrack: { generator: 'manual', keyframes: [locked] },
          },
        }
      : {};
    vi.mocked(window.noveltea.inspectProjectAudioWaveform).mockResolvedValue({
      ok: true,
      url: 'noveltea-asset://source/session/logo',
      contentHash,
      byteSize: 100,
      channels: null,
      durationSeconds: 1,
      recordingFingerprint: recording.fingerprint,
    });
    const generate = vi.mocked(window.noveltea.generateProjectAudioVisemes);
    const generated = {
      generator: 'acoustic',
      keyframes: hasSidecar
        ? [locked, { timeMs: 900, weights: { aa: 0.5 } }]
        : [{ timeMs: 900, weights: { aa: 0.5 } }],
    };
    generate.mockResolvedValueOnce({ recording, revealTimingTracks: [], visemeTrack: generated });
    admitNativeRendererCommandFixture(document);
    const { unmount } = render(<AssetEditor tab={tab} />);
    try {
      const button = await screen.findByRole('button', { name: 'Auto-Generate Visemes' });
      await waitFor(() => expect(button).toBeEnabled());
      fireEvent.click(button);
      await waitFor(() => {
        const live = useProjectStore.getState().document as typeof document;
        expect(live.speech?.logo).toEqual({
          recording,
          revealTimingTracks: hasSidecar ? [staleReveal] : [],
          visemeTrack: generated,
        });
      });
      expect(generate.mock.lastCall?.slice(1)).toEqual([
        'logo',
        contentHash,
        hasSidecar ? { ...document.speech?.logo, revealTimingTracks: [] } : null,
      ]);
      const saved = useProjectStore.getState().savedDocument as typeof document;
      expect(saved.speech?.logo).toEqual(document.speech?.logo);
      if (hasSidecar)
        expect(
          screen.getByRole('button', { name: 'Locked keyframe at 120 ms' }),
        ).toBeInTheDocument();
      else
        expect(
          (useProjectStore.getState().document as typeof document).assets.logo?.data,
        ).toMatchObject({ speechSidecar: true });
    } finally {
      unmount();
      vi.mocked(window.noveltea.inspectProjectAudioWaveform).mockResolvedValue({
        ok: true,
        url: 'noveltea-asset://source/session/audio',
        contentHash,
        byteSize: 1,
        durationSeconds: null,
        channels: null,
      });
    }
  });

  it('keeps numeric loop edits undoable when waveform admission is refused', async () => {
    const document = project();
    document.assets.logo!.data = {
      ...document.assets.logo!.data,
      kind: 'audio',
      source: { type: 'project-file', path: 'assets/audio/ambience.flac' },
      imageMetadata: null,
    };
    const inspect = vi.mocked(window.noveltea.inspectProjectAudioWaveform);
    inspect.mockResolvedValueOnce({
      ok: true,
      url: 'noveltea-asset://source/session/logo',
      contentHash: `sha256:${'a'.repeat(64)}`,
      byteSize: 66000,
      durationSeconds: null,
      channels: 2,
    });
    const read = vi.mocked(window.noveltea.readProjectAudioWaveformBytes);
    read.mockClear();
    admitNativeRendererCommandFixture(document);
    const view = render(<AssetEditor tab={tab} />);
    expect(await screen.findByText(/Waveform skipped: the audio duration/)).toBeInTheDocument();
    expect(view.container.querySelector('audio')).toHaveAttribute(
      'src',
      'noveltea-asset://source/session/logo',
    );
    expect(read).not.toHaveBeenCalled();
    fireEvent.click(screen.getByRole('button', { name: 'Enable loop' }));
    await waitFor(() => expect(screen.getByLabelText('End (ms)')).toHaveValue('1000'));
    fireEvent.change(screen.getByLabelText('Start (ms)'), { target: { value: '250' } });
    fireEvent.blur(screen.getByLabelText('Start (ms)'));
    await waitFor(() =>
      expect(
        (useProjectStore.getState().document as typeof document).assets.logo.data.audioLoop,
      ).toEqual({ startMs: 250, endMs: 1000 }),
    );
    await act(async () => {
      await useCommandStore.getState().undoAsync();
    });
    expect(screen.getByLabelText('Start (ms)')).toHaveValue('0');
    await act(async () => {
      await useCommandStore.getState().redoAsync();
    });
    expect(screen.getByLabelText('Start (ms)')).toHaveValue('250');
    fireEvent.error(view.container.querySelector('audio')!);
    expect(screen.getByText('Audio playback is unavailable for this source.')).toBeInTheDocument();
    expect(view.container.querySelector('audio')).toBeNull();
  });

  it('keeps numeric loop controls but no audio element above the original transport ceiling', async () => {
    const document = project();
    document.assets.logo!.data = {
      ...document.assets.logo!.data,
      kind: 'audio',
      source: { type: 'project-file', path: 'assets/audio/large.wav' },
      byteSize: PROJECT_ORIGINAL_ASSET_MAX_BYTES + 1,
      imageMetadata: null,
      audioLoop: { startMs: 200, endMs: 1200 },
    };
    vi.mocked(window.noveltea.inspectProjectAudioWaveform).mockResolvedValueOnce({
      ok: false,
      code: 'too-large',
      boundaryCode: 'source-too-large',
    });
    admitNativeRendererCommandFixture(document);
    const view = render(<AssetEditor tab={tab} />);
    expect(
      await screen.findByText('Audio playback is unavailable for this source.'),
    ).toBeInTheDocument();
    expect(view.container.querySelector('audio')).toBeNull();
    expect(screen.getByLabelText('Start (ms)')).toHaveValue('200');
    expect(screen.getByLabelText('End (ms)')).toHaveValue('1200');
  });

  it('does not invoke Web Audio when main rejects the verified PCM extent', async () => {
    const document = project();
    document.assets.logo!.data = {
      ...document.assets.logo!.data,
      kind: 'audio',
      source: { type: 'project-file', path: 'assets/audio/understated.flac' },
      imageMetadata: null,
      audioLoop: { startMs: 100, endMs: 900 },
    };
    const decodeAudioData = vi.fn();
    const close = vi.fn().mockResolvedValue(undefined);
    vi.stubGlobal(
      'AudioContext',
      class {
        sampleRate = 48000;
        state = 'running';
        decodeAudioData = decodeAudioData;
        close = close;
      },
    );
    vi.mocked(window.noveltea.inspectProjectAudioWaveform).mockResolvedValueOnce({
      ok: true,
      url: 'noveltea-asset://source/session/logo',
      contentHash: `sha256:${'d'.repeat(64)}`,
      byteSize: 66112,
      durationSeconds: 1,
      channels: 2,
    });
    const read = vi.mocked(window.noveltea.readProjectAudioWaveformBytes);
    read.mockResolvedValueOnce(null);
    admitNativeRendererCommandFixture(document);
    const view = render(<AssetEditor tab={tab} />);
    try {
      expect(
        await screen.findByText(/audio could not be verified within the reserved memory budget/),
      ).toBeInTheDocument();
      expect(read).toHaveBeenCalledWith(
        expect.any(String),
        'logo',
        `sha256:${'d'.repeat(64)}`,
        48000,
      );
      expect(decodeAudioData).not.toHaveBeenCalled();
      expect(close).toHaveBeenCalled();
      expect(view.container.querySelector('audio')).toHaveAttribute(
        'src',
        'noveltea-asset://source/session/logo',
      );
      expect(screen.getByLabelText('Start (ms)')).toHaveValue('100');
      expect(screen.getByLabelText('End (ms)')).toHaveValue('900');
    } finally {
      view.unmount();
      vi.unstubAllGlobals();
    }
  });

  it('commits a waveform handle drag once, restores it through Undo/Redo and schedules Test Loop', async () => {
    const document = project();
    document.assets.logo!.data = {
      ...document.assets.logo!.data,
      kind: 'audio',
      source: { type: 'project-file', path: 'assets/audio/loop.wav' },
      imageMetadata: null,
      audioLoop: { startMs: 2000, endMs: 8000 },
    };
    const sampleData = new Float32Array(480000);
    const buffer = {
      length: sampleData.length,
      numberOfChannels: 1,
      duration: 10,
      getChannelData: () => sampleData,
    };
    const source = {
      buffer: null,
      loop: false,
      loopStart: 0,
      loopEnd: 0,
      connect: vi.fn(),
      disconnect: vi.fn(),
      start: vi.fn(),
      stop: vi.fn(),
    };
    const context = {
      sampleRate: 48000,
      state: 'running',
      currentTime: 15,
      destination: {},
      decodeAudioData: vi.fn().mockResolvedValue(buffer),
      createBufferSource: vi.fn().mockReturnValue(source),
      resume: vi.fn().mockResolvedValue(undefined),
      close: vi.fn().mockResolvedValue(undefined),
    };
    vi.stubGlobal(
      'AudioContext',
      class {
        constructor() {
          return context;
        }
      },
    );
    const canvasContext = vi.spyOn(HTMLCanvasElement.prototype, 'getContext').mockReturnValue({
      clearRect: vi.fn(),
      fillRect: vi.fn(),
      beginPath: vi.fn(),
      moveTo: vi.fn(),
      lineTo: vi.fn(),
      stroke: vi.fn(),
    } as unknown as CanvasRenderingContext2D);
    const pause = vi.spyOn(HTMLMediaElement.prototype, 'pause').mockImplementation(() => {});
    vi.mocked(window.noveltea.inspectProjectAudioWaveform).mockResolvedValueOnce({
      ok: true,
      url: 'noveltea-asset://source/session/logo',
      contentHash: `sha256:${'c'.repeat(64)}`,
      byteSize: 100,
      durationSeconds: 10,
      channels: 1,
    });
    vi.mocked(window.noveltea.readProjectAudioWaveformBytes).mockResolvedValueOnce(
      new Uint8Array(100),
    );
    admitNativeRendererCommandFixture(document);
    const view = render(<AssetEditor tab={tab} />);
    try {
      const canvas = await screen.findByLabelText('Audio waveform and loop markers');
      vi.spyOn(canvas, 'getBoundingClientRect').mockReturnValue({
        x: 0,
        y: 0,
        left: 0,
        top: 0,
        right: 100,
        bottom: 80,
        width: 100,
        height: 80,
        toJSON: () => ({}),
      });
      Object.defineProperty(canvas, 'clientWidth', { value: 100 });
      Object.defineProperties(canvas, {
        setPointerCapture: { value: vi.fn() },
        hasPointerCapture: { value: () => true },
        releasePointerCapture: { value: vi.fn() },
      });
      fireEvent.pointerDown(canvas, { button: 0, clientX: 80, pointerId: 1 });
      fireEvent.pointerMove(canvas, { clientX: 60, pointerId: 1 });
      expect(screen.getByLabelText('End (ms)')).toHaveValue('6000');
      fireEvent.pointerUp(canvas, { clientX: 60, pointerId: 1 });
      await waitFor(() =>
        expect(
          (useProjectStore.getState().document as typeof document).assets.logo.data.audioLoop,
        ).toEqual({ startMs: 2000, endMs: 6000 }),
      );
      await act(async () => {
        await useCommandStore.getState().undoAsync();
      });
      expect(screen.getByLabelText('End (ms)')).toHaveValue('8000');
      await act(async () => {
        await useCommandStore.getState().redoAsync();
      });
      expect(screen.getByLabelText('End (ms)')).toHaveValue('6000');
      fireEvent.click(screen.getByRole('button', { name: 'Test Loop' }));
      await waitFor(() => expect(source.start).toHaveBeenCalledWith(15, 3));
      expect(source.loop).toBe(true);
      expect(source.loopStart).toBe(2);
      expect(source.loopEnd).toBe(6);
      view.unmount();
      expect(source.stop).toHaveBeenCalledTimes(1);
      expect(source.disconnect).toHaveBeenCalledTimes(1);
      expect(context.close).toHaveBeenCalledTimes(1);
    } finally {
      view.unmount();
      canvasContext.mockRestore();
      pause.mockRestore();
      vi.unstubAllGlobals();
    }
  });

  it('merges imported associations with changes made during the asynchronous file picker', async () => {
    const document = project();
    admitNativeRendererCommandFixture(document, '11111111-1111-4111-8111-111111111111');
    let finishImport!: (value: { paths: string[]; reused: string[] }) => void;
    vi.mocked(window.noveltea.importProjectAttachmentFiles).mockReturnValue(
      new Promise((resolve) => {
        finishImport = resolve;
      }),
    );
    render(<AssetEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'Import Files…' }));
    await waitFor(() => expect(window.noveltea.importProjectAttachmentFiles).toHaveBeenCalled());
    await act(async () => {
      const live = useProjectStore.getState().document as typeof document;
      expect(
        (
          await useCommandStore.getState().executeCommandAsync({
            type: 'project.applyPatch',
            label: 'Attach from another inspector',
            payload: assetAttachmentPatches(live, ['logo'], {
              kind: 'add',
              attachment: { path: 'support/other.md', purpose: 'other' },
            }),
            originSaveUnitId: 'record:assets:logo',
            persistencePolicy: 'manual-save',
          })
        ).ok,
      ).toBe(true);
      finishImport({ paths: ['support/imported.md'], reused: [] });
    });
    await waitFor(() =>
      expect(
        (useProjectStore.getState().document as typeof document).assets.logo.data.attachments,
      ).toEqual([
        { path: 'support/other.md', purpose: 'other' },
        { path: 'support/imported.md', purpose: 'reference' },
      ]),
    );
    await act(async () => {
      await useCommandStore.getState().undoAsync();
    });
    expect(
      (useProjectStore.getState().document as typeof document).assets.logo.data.attachments,
    ).toEqual([{ path: 'support/other.md', purpose: 'other' }]);
  });

  it('does not attach completed imports to a different active Project session', async () => {
    const document = project();
    admitNativeRendererCommandFixture(document, '11111111-1111-4111-8111-111111111111');
    let finishImport!: (value: { paths: string[]; reused: string[] }) => void;
    vi.mocked(window.noveltea.importProjectAttachmentFiles).mockReturnValue(
      new Promise((resolve) => {
        finishImport = resolve;
      }),
    );
    render(<AssetEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'Import Files…' }));
    await waitFor(() => expect(window.noveltea.importProjectAttachmentFiles).toHaveBeenCalled());
    const other = project();
    act(() => {
      admitNativeRendererCommandFixture(other, '22222222-2222-4222-8222-222222222222');
      finishImport({ paths: ['support/stale.md'], reused: [] });
    });
    await waitFor(() =>
      expect(screen.getByText(/active Project or Asset changed/i)).toBeInTheDocument(),
    );
    expect(
      (useProjectStore.getState().document as typeof document).assets.logo.data.attachments,
    ).toBeUndefined();
  });

  it('invalidates stale undo patches after a committed attachment file move', async () => {
    const document = project();
    document.assets.logo.data.attachments = [{ path: 'support/original.md', purpose: 'reference' }];
    admitNativeRendererCommandFixture(document, '11111111-1111-4111-8111-111111111111');
    vi.mocked(window.noveltea.inspectProjectAttachmentFile).mockImplementation(
      async (_session, filePath) => ({ path: filePath, exists: true, byteSize: 20 }),
    );
    vi.mocked(window.noveltea.mutateProjectSources).mockResolvedValue({
      ok: true,
      success: true,
      pathRemap: { 'support/original.md': 'support/moved.md' },
      changedPaths: ['support/original.md', 'support/moved.md'],
    });
    render(<AssetEditor tab={tab} />);
    await act(async () => {
      const live = useProjectStore.getState().document as typeof document;
      expect(
        (
          await useCommandStore.getState().executeCommandAsync({
            type: 'project.applyPatch',
            label: 'Rename attachment display name',
            payload: assetAttachmentPatches(live, ['logo'], {
              kind: 'replace',
              attachment: {
                path: 'support/original.md',
                purpose: 'reference',
                displayName: 'Notes',
              },
            }),
            originSaveUnitId: 'record:assets:logo',
            persistencePolicy: 'manual-save',
          })
        ).ok,
      ).toBe(true);
      useProjectStore.getState().markSaved();
    });
    fireEvent.click(screen.getByRole('button', { name: 'Move File' }));
    fireEvent.change(screen.getByLabelText('New Project file location'), {
      target: { value: 'support/moved.md' },
    });
    fireEvent.click(screen.getByRole('button', { name: 'Move and Update Links' }));
    await waitFor(() =>
      expect(
        (useProjectStore.getState().document as typeof document).assets.logo.data.attachments,
      ).toEqual([{ path: 'support/moved.md', purpose: 'reference', displayName: 'Notes' }]),
    );
    await waitFor(() => expect(useCommandStore.getState().history.entries).toHaveLength(0));
    expect((await useCommandStore.getState().undoAsync()).projectChanged).toBe(false);
    expect(
      (useProjectStore.getState().savedDocument as typeof document).assets.logo.data.attachments,
    ).toEqual([{ path: 'support/moved.md', purpose: 'reference', displayName: 'Notes' }]);
  });

  it('adds existing Project attachments and shares them atomically with other Assets', async () => {
    const document = project();
    document.assets.other = {
      id: 'other',
      label: 'Other',
      data: {
        kind: 'binary',
        source: { type: 'project-file', path: 'assets/other.bin' },
        aliases: [],
        imageMetadata: null,
      },
    };
    admitNativeRendererCommandFixture(document, '11111111-1111-4111-8111-111111111111');
    vi.mocked(window.noveltea.listProjectAttachmentFiles).mockResolvedValue({
      files: [{ path: 'support/licenses/font.txt', byteSize: 42 }],
    });
    vi.mocked(window.noveltea.inspectProjectAttachmentFile).mockImplementation(
      async (_session, filePath) => ({
        path: filePath,
        exists: true,
        byteSize: 42,
        preview: 'license text',
      }),
    );
    render(<AssetEditor tab={tab} />);
    expect(await screen.findByText('Attachments')).toBeInTheDocument();
    fireEvent.change(screen.getByLabelText('Existing Project file'), {
      target: { value: 'support/licenses/font.txt' },
    });
    fireEvent.click(screen.getByRole('button', { name: 'Attach Existing' }));
    await waitFor(() =>
      expect(
        (useProjectStore.getState().document as typeof document).assets.logo.data.attachments,
      ).toMatchObject([{ path: 'support/licenses/font.txt', purpose: 'reference' }]),
    );
    fireEvent.click(screen.getByRole('button', { name: 'Preview' }));
    expect(await screen.findByText('license text')).toBeInTheDocument();
    fireEvent.click(screen.getByRole('button', { name: 'Attach to Other Assets' }));
    fireEvent.click(screen.getByLabelText('Other'));
    fireEvent.click(screen.getByRole('button', { name: 'Attach Selected' }));
    await waitFor(() =>
      expect(
        (useProjectStore.getState().document as typeof document).assets.other.data.attachments,
      ).toMatchObject([{ path: 'support/licenses/font.txt', purpose: 'reference' }]),
    );
    expect(screen.getByText('Used by 2 Assets')).toBeInTheDocument();
    await act(async () => {
      await useCommandStore.getState().undoAsync();
    });
    expect(
      (useProjectStore.getState().document as typeof document).assets.other.data.attachments,
    ).toBeUndefined();
    expect(
      (useProjectStore.getState().document as typeof document).assets.logo.data.attachments,
    ).toHaveLength(1);
  });

  it('imports multiple supporting files as one undoable association without deleting physical files', async () => {
    const document = project();
    admitNativeRendererCommandFixture(document, '11111111-1111-4111-8111-111111111111');
    vi.mocked(window.noveltea.importProjectAttachmentFiles).mockResolvedValue({
      paths: ['support/references/one.md', 'support/references/two.md'],
      reused: [],
    });
    render(<AssetEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'Import Files…' }));
    await waitFor(() =>
      expect(
        (useProjectStore.getState().document as typeof document).assets.logo.data.attachments,
      ).toHaveLength(2),
    );
    expect(window.noveltea.importProjectAttachmentFiles).toHaveBeenCalledWith(
      expect.objectContaining({
        purpose: 'reference',
        projectSessionId: '11111111-1111-4111-8111-111111111111',
      }),
    );
    await act(async () => {
      await useCommandStore.getState().undoAsync();
    });
    expect(
      (useProjectStore.getState().document as typeof document).assets.logo.data.attachments,
    ).toBeUndefined();
    expect(window.noveltea.openProjectAttachmentFile).not.toHaveBeenCalled();
  });

  it('retains a rejected Asset tag change in two views and retries without losing the authored intent', async () => {
    const document = project();
    admitNativeRendererCommandFixture(document);
    const actualPatch = window.noveltea.nativeProjectPatch;
    const rejected = vi
      .spyOn(window.noveltea, 'nativeProjectPatch')
      .mockImplementationOnce(async (_id, revision) => ({
        accepted: false,
        error: 'Native rejected Asset tag update',
        baseWorkingRevision: revision,
        workingRevision: revision,
        affectedSnapshots: {},
        dirtyOwnerUpdates: {},
        projectDirty: false,
        projectValid: true,
        diagnosticsGeneration: 0,
        projectDiagnostics: [],
        graphProof: { graphGeneration: null, graphComplete: false, incompleteOwners: [] },
        affectedRecords: [],
        diagnosticsAdded: [],
        diagnosticsRemoved: [],
      }));
    render(<AssetEditor tab={tab} />);
    render(<AssetEditor tab={{ ...tab, id: 'tab:asset-detail:second' }} />);
    fireEvent.change(screen.getAllByLabelText('Asset tags')[0]!, {
      target: { value: 'Hero,' },
    });
    expect(screen.getAllByText('Hero')).toHaveLength(2);
    await waitFor(() =>
      expect(screen.getAllByText(/Native rejected Asset tag update/u)).toHaveLength(2),
    );
    expect((useProjectStore.getState().document as typeof document).editor.recordMetadata).toEqual(
      {},
    );
    expect(rejected).toHaveBeenCalledTimes(1);
    fireEvent.click(screen.getAllByRole('button', { name: /retry/i })[0]!);
    await waitFor(() =>
      expect(
        (useProjectStore.getState().document as typeof document).editor.recordMetadata,
      ).toMatchObject({ assets: { logo: { tags: ['Hero'] } } }),
    );
    expect(actualPatch).toBeTypeOf('function');
    expect(rejected).toHaveBeenCalledTimes(2);
    expect(screen.getAllByText('Hero')).toHaveLength(2);
  });

  it('keeps Asset tags immediate and combines edits during a 1 second native acknowledgment', async () => {
    const document = project();
    const native = admitNativeRendererCommandFixture(document);
    const held = holdFirstNativeProjectPatch();
    render(<AssetEditor tab={tab} />);
    const tags = screen.getByLabelText('Asset tags');
    fireEvent.change(tags, { target: { value: 'Hero,' } });
    expect(screen.getByText('Hero')).toBeInTheDocument();
    await waitFor(() => expect(held.isHeld()).toBe(true));
    fireEvent.change(tags, { target: { value: 'Pixel,' } });
    expect(screen.getByText('Pixel')).toBeInTheDocument();
    expect((useProjectStore.getState().document as typeof document).editor.recordMetadata).toEqual(
      {},
    );
    await new Promise((resolve) => setTimeout(resolve, 1000));
    expect(screen.getByText('Hero')).toBeInTheDocument();
    expect(screen.getByText('Pixel')).toBeInTheDocument();
    expect(native.patch).not.toHaveBeenCalled();

    await act(async () => held.release());
    await waitFor(() =>
      expect(
        (useProjectStore.getState().document as typeof document).editor.recordMetadata,
      ).toMatchObject({ assets: { logo: { tags: ['Hero', 'Pixel'] } } }),
    );
    expect(native.patch.mock.calls.length).toBeLessThanOrEqual(2);
  }, 15000);

  it('keeps image sampling visible through a 1 second native acknowledgment', async () => {
    const document = project();
    const native = admitNativeRendererCommandFixture(document);
    const held = holdFirstNativeProjectPatch();
    render(<AssetEditor tab={tab} />);
    const user = userEvent.setup();
    const samplingSection = screen.getByText('Image sampling').closest('section')!;
    const sampling = within(samplingSection).getByRole('combobox');
    expect(sampling).toHaveTextContent('Linear');
    await user.click(sampling);
    await user.click(await screen.findByRole('option', { name: 'Nearest' }));
    expect(sampling).toHaveTextContent('Nearest');
    await waitFor(() => expect(held.isHeld()).toBe(true));
    await new Promise((resolve) => setTimeout(resolve, 1000));
    expect(sampling).toHaveTextContent('Nearest');
    expect(
      (useProjectStore.getState().document as typeof document).assets.logo.data.sampling,
    ).toBeUndefined();
    expect(native.patch).not.toHaveBeenCalled();

    await act(async () => held.release());
    await waitFor(() =>
      expect(
        (useProjectStore.getState().document as typeof document).assets.logo.data.sampling,
      ).toBe('nearest'),
    );
    expect(sampling).toHaveTextContent('Nearest');
  }, 15000);

  it('shows a semantic Asset attachment purpose selection during a 1 second native acknowledgment', async () => {
    const document = project();
    document.assets.logo.data.attachments = [
      { path: 'support/reference.md', purpose: 'reference' },
    ];
    const native = admitNativeRendererCommandFixture(document);
    const held = holdFirstNativeProjectPatch();
    render(<AssetEditor tab={tab} />);
    const user = userEvent.setup();
    const row = screen.getByText('support/reference.md').closest('[data-workbench-anchor]')!;
    const purpose = within(row as HTMLElement).getByRole('combobox');
    await user.click(purpose);
    await user.click(await screen.findByRole('option', { name: 'Other' }));
    expect(purpose).toHaveTextContent('Other');
    await waitFor(() => expect(held.isHeld()).toBe(true));
    await new Promise((resolve) => setTimeout(resolve, 1000));
    expect(purpose).toHaveTextContent('Other');
    expect(
      (useProjectStore.getState().document as typeof document).assets.logo.data.attachments?.[0]
        ?.purpose,
    ).toBe('reference');
    expect(native.patch).not.toHaveBeenCalled();

    await act(async () => held.release());
    await waitFor(() =>
      expect(
        (useProjectStore.getState().document as typeof document).assets.logo.data.attachments?.[0]
          ?.purpose,
      ).toBe('other'),
    );
  }, 15000);

  it('loads and renders grouped embedded metadata beneath the Asset preview', async () => {
    let resolveInspection!: (
      value: Awaited<ReturnType<typeof window.noveltea.inspectProjectAssetMetadata>>,
    ) => void;
    vi.mocked(window.noveltea.inspectProjectAssetMetadata).mockReturnValue(
      new Promise((resolve) => {
        resolveInspection = resolve;
      }),
    );
    admitNativeRendererCommandFixture(project());
    useProjectStore.setState({ projectSessionId: '11111111-1111-4111-8111-111111111111' });

    render(<AssetEditor tab={tab} />);

    expect(screen.getByText('Loading embedded metadata…')).toBeInTheDocument();
    expect(window.noveltea.inspectProjectAssetMetadata).toHaveBeenCalledWith(
      '11111111-1111-4111-8111-111111111111',
      'logo',
    );

    resolveInspection({
      ok: true,
      status: 'ready',
      kind: 'image',
      contentHash: `sha256:${'a'.repeat(64)}`,
      groups: [
        {
          id: 'PNG',
          namespace: 'PNG',
          items: [
            {
              id: 'PNG/prompt/0',
              key: 'prompt',
              value: '{"prompt":"Moonlit room"}',
              valueKind: 'json',
            },
          ],
        },
      ],
    });

    expect(await screen.findByText('Embedded metadata')).toBeInTheDocument();
    expect(screen.getByText('PNG')).toBeInTheDocument();
    expect(screen.getByText('prompt')).toBeInTheDocument();
    expect(screen.getByText('{"prompt":"Moonlit room"}')).toBeInTheDocument();
    expect(screen.getByText('Original name')).toBeInTheDocument();
  });

  it('filters, expands, and safely describes exhaustive metadata values', async () => {
    vi.mocked(window.noveltea.inspectProjectAssetMetadata).mockResolvedValue({
      ok: true,
      status: 'ready',
      kind: 'image',
      contentHash: `sha256:${'a'.repeat(64)}`,
      warnings: ['aggregate-limit-reached'],
      generation: {
        prompt: 'Recognized summary remains visible',
        facts: [],
      },
      groups: [
        {
          id: 'PNG',
          namespace: 'PNG',
          items: [
            {
              id: 'PNG/prompt/0',
              key: 'prompt',
              value: '{"prompt":"Moonlit room","steps":20}',
              valueKind: 'json',
            },
            {
              id: 'PNG/comment/0',
              key: 'Comment',
              value:
                'A long ordinary metadata value that should expand inline when selected by the user because it exceeds the compact row threshold.',
              valueKind: 'text',
            },
            {
              id: 'PNG/signature/0',
              key: 'Signature',
              value: '',
              valueKind: 'binary',
              byteSize: 1578,
            },
            {
              id: 'PNG/workflow/0',
              key: 'workflow',
              value: '',
              valueKind: 'limited',
              byteSize: 9000000,
              limitReason: 'value-too-large',
            },
          ],
        },
      ],
    });
    admitNativeRendererCommandFixture(project());
    useProjectStore.setState({ projectSessionId: '11111111-1111-4111-8111-111111111111' });

    render(<AssetEditor tab={tab} />);

    expect(
      await screen.findByText(
        'Some metadata values were not loaded because the inspection limit was reached.',
      ),
    ).toBeInTheDocument();
    expect(screen.getByText('Binary data (1578 bytes)')).toBeInTheDocument();
    expect(
      screen.getByText('Not loaded (9000000 bytes) — inspection limit reached'),
    ).toBeInTheDocument();

    fireEvent.click(screen.getByText('{"prompt":"Moonlit room","steps":20}'));
    const jsonViewer = screen.getByLabelText('prompt JSON');
    expect(jsonViewer).toHaveAttribute('readonly');
    expect(jsonViewer).toHaveClass('resize-y');
    expect(jsonViewer).toHaveValue('{\n  "prompt": "Moonlit room",\n  "steps": 20\n}');
    expect(screen.getAllByRole('button', { name: 'Copy' }).length).toBeGreaterThanOrEqual(2);

    fireEvent.click(
      screen.getByText(
        'A long ordinary metadata value that should expand inline when selected by the user because it exceeds the compact row threshold.',
      ),
    );
    expect(
      screen.getAllByText(
        'A long ordinary metadata value that should expand inline when selected by the user because it exceeds the compact row threshold.',
      )[1],
    ).toHaveClass('max-h-40', 'overflow-auto');

    fireEvent.change(screen.getByLabelText('Filter metadata'), { target: { value: 'moonlit' } });
    expect(screen.getByText('prompt')).toBeInTheDocument();
    expect(screen.queryByText('Signature')).not.toBeInTheDocument();

    fireEvent.change(screen.getByLabelText('Filter metadata'), { target: { value: 'png' } });
    expect(screen.getByText('Signature')).toBeInTheDocument();
    expect(screen.getByText('workflow')).toBeInTheDocument();

    fireEvent.change(screen.getByLabelText('Filter metadata'), { target: { value: 'signature' } });
    expect(screen.getByText('Signature')).toBeInTheDocument();
    expect(screen.queryByText('prompt')).not.toBeInTheDocument();
    expect(screen.getByText('Recognized summary remains visible')).toBeInTheDocument();
  });

  it('captures and restores exhaustive metadata viewer state through serialized Asset tab state', async () => {
    const longPrompt = 'Moonlit bedroom '.repeat(30);
    const longNegativePrompt = 'people '.repeat(50);
    vi.mocked(window.noveltea.inspectProjectAssetMetadata).mockResolvedValue({
      ok: true,
      status: 'ready',
      kind: 'image',
      contentHash: `sha256:${'a'.repeat(64)}`,
      generation: {
        prompt: longPrompt,
        negativePrompt: longNegativePrompt,
        facts: [],
      },
      groups: [
        {
          id: 'PNG',
          namespace: 'PNG',
          items: [
            {
              id: 'PNG/tEXt/workflow/0',
              key: 'workflow',
              value: '{"nodes":[1,2,3]}',
              valueKind: 'json',
            },
            {
              id: 'PNG/tEXt/comment/0',
              key: 'comment',
              value: 'ordinary metadata '.repeat(10),
              valueKind: 'text',
            },
          ],
        },
      ],
    });
    admitNativeRendererCommandFixture(project());
    useProjectStore.setState({ projectSessionId: '11111111-1111-4111-8111-111111111111' });

    const firstView = render(<AssetEditor tab={tab} />);
    await screen.findByText('workflow');
    fireEvent.change(screen.getByLabelText('Filter metadata'), {
      target: { value: 'PNG' },
    });
    for (const button of screen.getAllByRole('button', { name: 'Show more' }))
      fireEvent.click(button);
    fireEvent.click(screen.getByText('{"nodes":[1,2,3]}'));
    const commentRow = screen.getByText('comment').parentElement;
    const commentValueButton = commentRow?.querySelector('button');
    if (!(commentValueButton instanceof HTMLButtonElement))
      throw new Error('Expected comment row value button.');
    fireEvent.click(commentValueButton);

    const textarea = await screen.findByLabelText('workflow JSON');
    Object.defineProperty(textarea, 'offsetHeight', { configurable: true, value: 286 });
    textarea.scrollTop = 37;
    textarea.scrollLeft = 4;
    const ordinaryViewer = screen.getByLabelText('comment value');
    ordinaryViewer.scrollTop = 22;
    ordinaryViewer.scrollLeft = 2;
    const outer = screen.getByTestId('asset-editor-scroll');
    outer.scrollTop = 180;
    outer.scrollLeft = 7;

    captureWorkbenchTabState(tab.id);
    const serialized = serializeWorkbenchTabStates([tab.id]);
    expect(serialized[tab.id]?.payload).toMatchObject({
      scroll: { scrollTop: 180, scrollLeft: 7 },
      metadata: {
        contentHash: `sha256:${'a'.repeat(64)}`,
        filter: 'PNG',
        expandedItemIds: ['PNG/tEXt/workflow/0', 'PNG/tEXt/comment/0'],
        promptExpanded: true,
        negativePromptExpanded: true,
        itemScroll: {
          'PNG/tEXt/workflow/0': { scrollTop: 37, scrollLeft: 4 },
          'PNG/tEXt/comment/0': { scrollTop: 22, scrollLeft: 2 },
        },
        jsonHeights: { 'PNG/tEXt/workflow/0': 286 },
      },
    });

    firstView.unmount();
    clearWorkbenchTabStates();
    restoreSerializedWorkbenchTabStates(serialized);
    render(<AssetEditor tab={tab} />);

    expect(await screen.findByDisplayValue('PNG')).toBeInTheDocument();
    await waitFor(() =>
      expect(screen.getAllByRole('button', { name: 'Show less' })).toHaveLength(2),
    );
    const restoredTextarea = await screen.findByLabelText('workflow JSON');
    await waitFor(() => {
      expect(restoredTextarea.style.height).toBe('286px');
      expect(restoredTextarea.scrollTop).toBe(37);
      expect(restoredTextarea.scrollLeft).toBe(4);
      expect(screen.getByLabelText('comment value').scrollTop).toBe(22);
      expect(screen.getByLabelText('comment value').scrollLeft).toBe(2);
      expect(screen.getByTestId('asset-editor-scroll').scrollTop).toBe(180);
      expect(screen.getByTestId('asset-editor-scroll').scrollLeft).toBe(7);
    });
  });

  it.each([false, true])(
    'restores outer scroll after delayed layout unless interrupted (%s)',
    async (interrupted) => {
      let finishInspection!: (
        value: Awaited<ReturnType<typeof window.noveltea.inspectProjectAssetMetadata>>,
      ) => void;
      vi.mocked(window.noveltea.inspectProjectAssetMetadata).mockImplementation(
        () =>
          new Promise((resolve) => {
            finishInspection = resolve;
          }),
      );
      const positions = new WeakMap<Element, number>();
      const getter = vi
        .spyOn(Element.prototype, 'scrollTop', 'get')
        .mockImplementation(function (this: Element) {
          return positions.get(this) ?? 0;
        });
      const setter = vi.spyOn(Element.prototype, 'scrollTop', 'set').mockImplementation(function (
        this: Element,
        value: number,
      ) {
        // Model browser clamping until the restored JSON viewer contributes its full height.
        const ready = this.querySelector('textarea')?.style.height === '400px';
        positions.set(
          this,
          this.getAttribute('data-testid') === 'asset-editor-scroll' && !ready ? 0 : value,
        );
      });
      try {
        admitNativeRendererCommandFixture(project());
        useProjectStore.setState({ projectSessionId: '11111111-1111-4111-8111-111111111111' });
        restoreSerializedWorkbenchTabStates({
          [tab.id]: {
            schema: 'noveltea.editor.asset-detail-tab-state',
            payload: {
              scroll: { scrollTop: 300, scrollLeft: 0 },
              metadata: {
                contentHash: `sha256:${'a'.repeat(64)}`,
                filter: '',
                expandedItemIds: ['workflow'],
                promptExpanded: false,
                negativePromptExpanded: false,
                itemScroll: {},
                jsonHeights: { workflow: 400 },
              },
            },
          },
        });
        render(<AssetEditor tab={tab} />);
        const outer = screen.getByTestId('asset-editor-scroll');
        expect(outer.scrollTop).toBe(0);
        if (interrupted) fireEvent.wheel(outer, { deltaY: 10 });
        await act(async () =>
          finishInspection({
            ok: true,
            status: 'ready',
            kind: 'image',
            contentHash: `sha256:${'a'.repeat(64)}`,
            groups: [
              {
                id: 'PNG',
                namespace: 'PNG',
                items: [
                  { id: 'workflow', key: 'workflow', value: '{"nodes":[]}', valueKind: 'json' },
                ],
              },
            ],
          }),
        );
        expect(screen.getByLabelText('workflow JSON').style.height).toBe('400px');
        expect(outer.scrollTop).toBe(interrupted ? 0 : 300);
      } finally {
        getter.mockRestore();
        setter.mockRestore();
      }
    },
  );

  it('discards metadata-specific tab state after a content-hash change while restoring outer scroll', async () => {
    restoreSerializedWorkbenchTabStates({
      [tab.id]: {
        schema: 'noveltea.editor.asset-detail-tab-state',
        payload: {
          scroll: { scrollTop: 140, scrollLeft: 3 },
          metadata: {
            contentHash: `sha256:${'a'.repeat(64)}`,
            filter: 'workflow',
            expandedItemIds: ['PNG/tEXt/workflow/0'],
            promptExpanded: true,
            negativePromptExpanded: true,
            itemScroll: { 'PNG/tEXt/workflow/0': { scrollTop: 25, scrollLeft: 0 } },
            jsonHeights: { 'PNG/tEXt/workflow/0': 300 },
          },
        },
      },
    });
    const changedProject = project();
    changedProject.assets.logo!.data = {
      ...changedProject.assets.logo!.data,
      contentHash: `sha256:${'b'.repeat(64)}`,
    };
    vi.mocked(window.noveltea.inspectProjectAssetMetadata).mockResolvedValue({
      ok: true,
      status: 'ready',
      kind: 'image',
      contentHash: `sha256:${'b'.repeat(64)}`,
      groups: [
        {
          id: 'PNG',
          namespace: 'PNG',
          items: [
            {
              id: 'PNG/tEXt/workflow/0',
              key: 'workflow',
              value: '{"nodes":[4,5,6]}',
              valueKind: 'json',
            },
          ],
        },
      ],
    });
    admitNativeRendererCommandFixture(changedProject);
    useProjectStore.setState({ projectSessionId: '11111111-1111-4111-8111-111111111111' });

    render(<AssetEditor tab={tab} />);

    await screen.findByText('workflow');
    await waitFor(() => expect(screen.getByTestId('asset-editor-scroll').scrollTop).toBe(140));
    expect(screen.getByLabelText('Filter metadata')).toHaveValue('');
    expect(screen.queryByLabelText('workflow JSON')).not.toBeInTheDocument();
  });

  it('renders recognized unverified C2PA provenance above the exhaustive raw metadata', async () => {
    vi.mocked(window.noveltea.inspectProjectAssetMetadata).mockResolvedValue({
      ok: true,
      status: 'ready',
      kind: 'image',
      contentHash: `sha256:${'a'.repeat(64)}`,
      c2pa: { trust: 'unverified' },
      provenance: {
        stages: [
          {
            id: 'openai-created-0',
            role: 'generated',
            provider: { id: 'openai', label: 'OpenAI' },
            model: { id: 'openai.gpt-image', label: 'gpt-image 2.0' },
          },
          {
            id: 'google-synthid-1',
            role: 'edited',
            provider: { id: 'google', label: 'Google' },
            tool: { id: 'google.synthid', label: 'SynthID' },
          },
        ],
      },
      groups: [
        {
          id: 'C2PA',
          namespace: 'C2PA',
          items: [
            {
              id: 'C2PA/action/0',
              key: 'actions[0].action',
              value: 'c2pa.created',
              valueKind: 'text',
            },
          ],
        },
      ],
    });
    admitNativeRendererCommandFixture(project());
    useProjectStore.setState({ projectSessionId: '11111111-1111-4111-8111-111111111111' });

    render(<AssetEditor tab={tab} />);

    expect(await screen.findByText('Generated with gpt-image 2.0')).toBeInTheDocument();
    expect(screen.getByText('Edited with SynthID')).toBeInTheDocument();
    expect(screen.getByText('Embedded claim · unverified')).toBeInTheDocument();
    expect(screen.queryByText('Verified provenance')).not.toBeInTheDocument();
    expect(screen.getByText('C2PA')).toBeInTheDocument();
    expect(screen.getByText('actions[0].action')).toBeInTheDocument();
    expect(screen.getByText('c2pa.created')).toBeInTheDocument();
  });

  it('renders NovelTea ComfyUI prompt semantics and compact generation facts', async () => {
    vi.mocked(window.noveltea.inspectProjectAssetMetadata).mockResolvedValue({
      ok: true,
      status: 'ready',
      kind: 'image',
      contentHash: `sha256:${'a'.repeat(64)}`,
      provenance: {
        stages: [
          {
            id: 'noveltea-comfyui-generation',
            role: 'generated',
            tool: { id: 'comfyui', label: 'ComfyUI' },
            model: { id: 'black-forest-labs.flux-2-klein-4b', label: 'Flux 2 Klein 4B' },
          },
        ],
      },
      generation: {
        prompt: 'Moonlit bedroom',
        negativePrompt: 'people',
        facts: [
          { id: 'model', value: 'Flux 2 Klein 4B' },
          { id: 'seed', value: '42' },
          { id: 'dimensions', value: '1920 × 1080' },
        ],
      },
      groups: [],
    });
    admitNativeRendererCommandFixture(project());
    useProjectStore.setState({ projectSessionId: '11111111-1111-4111-8111-111111111111' });

    render(<AssetEditor tab={tab} />);

    expect(await screen.findByText(/Generated with Flux 2 Klein 4B/)).toBeInTheDocument();
    expect(screen.getByText('Moonlit bedroom')).toBeInTheDocument();
    expect(screen.getByText('people')).toBeInTheDocument();
    expect(screen.getByText('Model:')).toBeInTheDocument();
    expect(screen.getByText('Seed:')).toBeInTheDocument();
    expect(screen.getByText('Dimensions:')).toBeInTheDocument();
    expect(screen.getAllByRole('button', { name: 'Copy' })).toHaveLength(2);
  });

  it('shows successful-empty, failure, and unsupported metadata inspection states', async () => {
    admitNativeRendererCommandFixture(project());
    useProjectStore.setState({ projectSessionId: '11111111-1111-4111-8111-111111111111' });

    const emptyView = render(<AssetEditor tab={tab} />);
    expect(await screen.findByText('No embedded metadata found.')).toBeInTheDocument();
    emptyView.unmount();

    vi.mocked(window.noveltea.inspectProjectAssetMetadata).mockResolvedValue({
      ok: false,
      status: 'failure',
      code: 'revision-mismatch',
      boundaryCode: 'source-revision-mismatch',
      message: 'Asset source changed before inspection completed.',
    });
    const failureView = render(<AssetEditor tab={tab} />);
    expect(
      await screen.findByText('Asset source changed before inspection completed.'),
    ).toBeInTheDocument();
    failureView.unmount();

    const audioProject = project();
    audioProject.assets.logo!.data = {
      ...audioProject.assets.logo!.data,
      kind: 'audio',
      imageMetadata: null,
    };
    admitNativeRendererCommandFixture(audioProject);
    useProjectStore.setState({ projectSessionId: '11111111-1111-4111-8111-111111111111' });
    vi.mocked(window.noveltea.inspectProjectAssetMetadata).mockResolvedValue({
      ok: true,
      status: 'unsupported',
      kind: 'audio',
      contentHash: `sha256:${'a'.repeat(64)}`,
      groups: [],
    });

    render(<AssetEditor tab={tab} />);
    expect(
      await screen.findByText('Embedded metadata inspection is not supported for this Asset.'),
    ).toBeInTheDocument();
  });

  it('requests fresh metadata when the Asset content hash changes', async () => {
    const firstProject = project();
    admitNativeRendererCommandFixture(firstProject);
    useProjectStore.setState({ projectSessionId: '11111111-1111-4111-8111-111111111111' });
    render(<AssetEditor tab={tab} />);
    await waitFor(() =>
      expect(window.noveltea.inspectProjectAssetMetadata).toHaveBeenCalledTimes(1),
    );

    const changedProject = project();
    changedProject.assets.logo!.data = {
      ...changedProject.assets.logo!.data,
      contentHash: `sha256:${'b'.repeat(64)}`,
    };
    admitNativeRendererCommandFixture(changedProject);
    useProjectStore.setState({ projectSessionId: '11111111-1111-4111-8111-111111111111' });

    await waitFor(() =>
      expect(window.noveltea.inspectProjectAssetMetadata).toHaveBeenCalledTimes(2),
    );
  });

  it('shows separate rough estimated range and actual cached size and prepares export preview for a platform target', async () => {
    const videoProject = project();
    videoProject.assets.clip = {
      id: 'clip',
      label: 'Clip',
      data: {
        kind: 'video',
        source: { type: 'project-file', path: 'assets/video/clip.mp4' },
        imageMetadata: null,
        contentHash: `sha256:${'c'.repeat(64)}`,
        aliases: [],
        attachments: [],
      },
    };
    videoProject.export.profiles = [
      {
        format: 'noveltea.platform-export-profile',
        id: 'web-release',
        label: 'Web Release',
        target: 'web',
        architecture: 'wasm32',
        buildFlavor: 'release',
        playerVariant: 'standard',
        packageAccess: 'web-fetch',
        compression: 'default',
        includeDebugSymbols: false,
        excludeUnusedAssets: true,
        includeShaderSources: false,
        assetMemory: { kind: 'builtin', preset: 'balanced' },
        video: { quality: 'low', maxResolution: { kind: 'preset', preset: '480p' } },
        localization: { locales: ['en'], defaultLocale: 'en', quality: 'release' },
        web: {
          artifact: 'directory-zip',
          threaded: true,
          pwa: false,
          display: 'standalone',
          basePath: '/',
          serviceWorker: 'disabled',
        },
      },
    ];
    admitNativeRendererCommandFixture(videoProject, '11111111-1111-4111-8111-111111111111');
    vi.mocked(window.noveltea.videoPreparationStatus).mockResolvedValue({
      state: 'ready',
      width: 1920,
      height: 1080,
      endpointMs: 10_000,
    });
    vi.mocked(window.noveltea.inspectExportVideoCache).mockResolvedValue({
      ok: true,
      entries: {
        runtime: { cached: false, contentHash: '1'.repeat(64) },
      },
    });
    vi.mocked(window.noveltea.prepareVideoForExport).mockResolvedValue({
      ok: true,
      contentHash: '2'.repeat(64),
      videoBytes: 245_760,
      alphaBytes: 0,
      totalBytes: 245_760,
      width: 1920,
      height: 1080,
      endpointMs: 10_000,
      previewUrl: `noveltea-asset://prepared-video/11111111-1111-4111-8111-111111111111/${'2'.repeat(64)}`,
    });

    const videoTab = {
      ...tab,
      id: 'asset:clip',
      title: 'Clip',
      resource: {
        ...tab.resource!,
        collection: 'assets' as const,
        entityId: 'clip',
        stableId: 'assets:clip',
      },
    };
    render(<AssetEditor tab={videoTab} />);

    const estimated = await screen.findByTestId('video-estimated-size-range');
    const actual = screen.getByTestId('video-actual-cached-size');
    expect(estimated).toHaveTextContent(/Estimated size \(rough range\)/i);
    expect(estimated).toHaveTextContent(/VBR VP9/i);
    expect(actual).toHaveTextContent(/Not cached yet/i);

    fireEvent.click(screen.getByTestId('video-prepare-for-export-button'));
    await waitFor(() =>
      expect(window.noveltea.prepareVideoForExport).toHaveBeenCalledWith(
        '11111111-1111-4111-8111-111111111111',
        'clip',
        null,
      ),
    );
    await waitFor(() => expect(actual).toHaveTextContent(/verified in cache/i));
    expect(screen.getByTestId('video-export-quality-preview')).toBeInTheDocument();
  });

  it('renders an inline video player in AssetPreview and falls back cleanly on decode error', async () => {
    const document = project();
    document.assets.logo!.data = {
      ...document.assets.logo!.data,
      kind: 'video',
      source: { type: 'project-file', path: 'assets/video/clip.mp4' },
      extension: '.mp4',
      mimeType: 'video/mp4',
      imageMetadata: null,
    };
    vi.mocked(window.noveltea.resolveProjectOriginalAssetUrl).mockResolvedValue({
      ok: true,
      url: 'noveltea-asset://source/session/logo',
      contentHash: `sha256:${'a'.repeat(64)}`,
      byteSize: 4096,
    });
    admitNativeRendererCommandFixture(document);

    render(<AssetEditor tab={tab} />);

    const player = await screen.findByTestId('asset-video-preview');
    expect(player.tagName).toBe('VIDEO');
    expect(player).toHaveAttribute('src', 'noveltea-asset://source/session/logo');
    expect(player).toHaveAttribute('controls');

    fireEvent.error(player);
    expect(
      await screen.findByText(/This video format cannot be played directly here/i),
    ).toBeVisible();
  });

  it('persists and restores Audio Asset speech and audition state across tab switches without auto-playing', async () => {
    const contentHash = `sha256:${'c'.repeat(64)}` as const;
    const recording = { fingerprint: `xxh3-128:${'e'.repeat(32)}`, durationMs: 2000 };
    const baseCharacter = defaultCharacterData('Iris');
    const characterData = {
      ...baseCharacter,
      defaults: { ...baseCharacter.defaults, profileId: 'world', expressionId: 'neutral' },
      expressions: [...baseCharacter.expressions, { id: 'happy', label: 'Happy', profiles: [] }],
      profiles: [
        {
          id: 'world',
          label: 'World',
          kind: 'model-3d' as const,
          asset: { $ref: { collection: 'assets' as const, id: 'hero-model' } },
          defaultPoseId: 'rest',
          poses: [
            { id: 'rest', label: 'Rest' },
            { id: 'talk', label: 'Talk' },
          ],
          automaticAnimations: { blink: null, speaking: null },
        },
        {
          id: 'closeup',
          label: 'Closeup',
          kind: 'model-3d' as const,
          asset: { $ref: { collection: 'assets' as const, id: 'hero-model' } },
          defaultPoseId: 'focus',
          poses: [{ id: 'focus', label: 'Focus' }],
          automaticAnimations: { blink: null, speaking: null },
        },
      ],
    };

    const document = project();
    document.localization = {
      ...document.localization,
      defaultLocale: 'en',
      locales: {
        en: { supported: true, parentLocale: null, fontStack: null, displayName: 'English' },
        ja: { supported: true, parentLocale: null, fontStack: null, displayName: 'Japanese' },
      },
    };
    document.characters = {
      iris: { id: 'iris', label: 'Iris', data: characterData },
    };
    document.assets.logo!.data = {
      ...document.assets.logo!.data,
      kind: 'audio',
      source: { type: 'project-file', path: 'assets/audio/voice.ogg' },
      extension: '.ogg',
      contentHash,
      imageMetadata: null,
      speechSidecar: true,
      preview: { durationSeconds: 2 },
    };
    document.speech = {
      logo: {
        recording,
        revealTimingTracks: [
          {
            dialogue: 'intro',
            line: 'line-1',
            voiceCue: 'voice-1',
            textLocale: 'ja',
            displayFingerprint: `xxh3-128:${'1'.repeat(32)}`,
            spokenFingerprint: `xxh3-128:${'2'.repeat(32)}`,
            markers: [
              { timeMs: 0, grapheme: 0, locked: true },
              { timeMs: 1000, grapheme: 3 },
              { timeMs: 2000, grapheme: 6, locked: true },
            ],
          },
        ],
        visemeTrack: {
          generator: 'manual',
          keyframes: [
            { timeMs: 250, weights: { aa: 1 } },
            { timeMs: 800, weights: { oh: 0.75 } },
          ],
        },
      },
    };
    vi.mocked(window.noveltea.inspectProjectAudioWaveform).mockResolvedValue({
      ok: true,
      url: 'noveltea-asset://source/session/logo',
      contentHash,
      byteSize: 100,
      channels: null,
      durationSeconds: 2,
      recordingFingerprint: recording.fingerprint,
    });
    admitNativeRendererCommandFixture(document);
    useProjectStore.setState({ projectSessionId: '11111111-1111-4111-8111-111111111111' });

    const user = userEvent.setup();
    const first = render(<AssetEditor tab={tab} />);

    // Select locale, audition Character/Profile/Pose/Expression/weight, zoom, loop, viseme keyframe.
    await user.click(screen.getByRole('combobox', { name: 'Text locale' }));
    await user.click(await screen.findByRole('option', { name: 'ja' }));

    await user.click(screen.getByRole('combobox', { name: 'Character' }));
    await user.click(await screen.findByRole('option', { name: 'Iris' }));
    await user.click(screen.getByRole('combobox', { name: 'Pose' }));
    await user.click(await screen.findByRole('option', { name: 'Talk' }));
    await user.click(screen.getByRole('combobox', { name: 'Expression' }));
    await user.click(await screen.findByRole('option', { name: 'Happy' }));
    const weightInput = screen.getByLabelText('Expression weight') as HTMLInputElement;
    fireEvent.change(weightInput, { target: { value: '0.65' } });

    await user.click(screen.getByRole('button', { name: 'Zoom in' }));
    await user.click(screen.getByRole('button', { name: 'Loop selection' }));
    fireEvent.pointerDown(screen.getByTitle('1000ms → #3'));
    await user.click(screen.getByRole('button', { name: 'Keyframe at 800 ms' }));

    const captured = captureWorkbenchTabState(tab.id);
    expect(captured?.schema).toBe('noveltea.editor.asset-detail-tab-state');
    const serialized = serializeWorkbenchTabStates([tab.id]);
    expect(serialized[tab.id]?.payload).toMatchObject({
      speech: {
        selectedLocale: 'ja',
        audition: {
          characterId: 'iris',
          profileId: 'world',
          poseId: 'talk',
          expressionId: 'happy',
          weight: 0.65,
        },
        waveform: {
          playheadMs: 800,
          zoom: 1.5,
          loopEnabled: true,
          selectedMarkerIndex: 1,
        },
        visemeLane: {
          selectedTime: 800,
          viseme: 'oh',
        },
      },
    });

    // Simulate switching away and back (unmount, reload serialized workbench state, remount).
    first.unmount();
    clearWorkbenchTabStates();
    restoreSerializedWorkbenchTabStates(serialized);

    const second = render(<AssetEditor tab={tab} />);
    const preview = await screen.findByTestId('audition-derived-preview');
    expect(JSON.parse(preview.getAttribute('data-inputs')!)).toMatchObject({
      characterId: 'iris',
      profileId: 'world',
      poseId: 'talk',
      expressionId: 'happy',
      weight: 0.65,
    });
    expect(screen.getByRole('button', { name: 'Keyframe at 800 ms' })).toHaveAttribute(
      'aria-pressed',
      'true',
    );
    expect(screen.getByRole('button', { name: 'Play' })).toBeInTheDocument();
    expect(screen.getByLabelText('Pan waveform')).toBeInTheDocument();
    expect(
      (captureWorkbenchTabState(tab.id)?.payload as Record<string, unknown>)?.speech,
    ).toMatchObject({
      selectedLocale: 'ja',
      waveform: { selectedMarkerIndex: 1 },
    });

    // Verify defensive clamping and fallback for deleted character/locale and out-of-range values.
    second.unmount();
    clearWorkbenchTabStates();
    restoreSerializedWorkbenchTabStates({
      [tab.id]: {
        schema: 'noveltea.editor.asset-detail-tab-state',
        payload: {
          speech: {
            selectedLocale: 'deleted-locale',
            selectedUseKey: 'missing:use:key',
            audition: {
              characterId: 'deleted-char',
              profileId: 'missing',
              poseId: 'missing',
              expressionId: 'missing',
              weight: 42,
            },
            waveform: {
              playheadMs: 99_999,
              zoom: 500,
              panRatio: -5,
              selection: { startMs: 1500, endMs: 99_999 },
              toolMode: 'select',
              loopEnabled: true,
              revealMode: 'instant',
              selectedMarkerIndex: 999,
              snapOptions: {
                enabled: false,
                thresholdMs: -10,
                onsets: false,
                peaks: true,
                words: false,
                playhead: true,
                cuesAndMarkers: false,
              },
            },
            visemeLane: {
              selectedTime: 99_999,
              viseme: 'not-a-viseme',
            },
          },
        },
      },
    });
    render(<AssetEditor tab={tab} />);
    await waitFor(() => {
      const clamped = captureWorkbenchTabState(tab.id)?.payload as Record<string, unknown>;
      expect(clamped?.speech).toMatchObject({
        selectedLocale: 'en',
        audition: {
          characterId: '',
          weight: 1,
        },
        waveform: {
          playheadMs: 2000,
          zoom: 32,
          panRatio: 0,
          selection: { startMs: 1500, endMs: 2000 },
          toolMode: 'select',
          loopEnabled: true,
          revealMode: 'instant',
          selectedMarkerIndex: null,
          snapOptions: {
            enabled: false,
            thresholdMs: 0,
            onsets: false,
            peaks: true,
            words: false,
            playhead: true,
            cuesAndMarkers: false,
          },
        },
        visemeLane: {
          selectedTime: null,
          viseme: 'aa',
        },
      });
    });
    expect(screen.queryByTestId('audition-derived-preview')).not.toBeInTheDocument();
  });
});
