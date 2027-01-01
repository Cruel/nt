import { admitNativeRendererCommandFixture } from '../test-support/native-acknowledged-command-fixture';
import { beforeEach, describe, expect, it, vi } from 'vite-plus/test';
import { act, fireEvent, render, screen, waitFor, within } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { useEffect } from 'react';
import { DialogueEditor } from '@/editors/dialogues/DialogueEditor';
import { projectEdits } from '@/commands/project-editing';
import { saveActiveSaveUnit } from '@/project/project-save-coordinator';
import { useCommandStore } from '@/commands/command-store';
import { useProjectStore } from '@/project/project-store';
import { usePendingInputStore } from '@/workbench/pending-input-store';
import { useDraftDirtyStore } from '@/workbench/draft-dirty-store';
import {
  captureWorkbenchTabState,
  clearWorkbenchTabStates,
  setWorkbenchTabState,
  useWorkbenchTabStateStore,
} from '@/workbench/workbench-tab-state';
import type { WorkbenchTab } from '@/workbench/workbench-types';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { defaultCharacterData } from '../../shared/project-schema/authoring-characters';
import { defaultLayoutData } from '../../shared/project-schema/authoring-layouts';
import { defaultDialogueData } from '../../shared/project-schema/authoring-dialogues';
import { defaultStageData } from '../../shared/project-schema/authoring-spatial';
import { holdFirstNativeProjectPatch } from '../test-support/native-acknowledged-command-fixture';
import type {
  AppliedPreviewDocumentResult,
  PreviewRootKey,
} from '../../shared/focused-preview-contracts';
import type { PreviewHostLease } from '@/preview/preview-host-pool';

const speechHost = vi.hoisted(() => ({ sample: vi.fn(), release: vi.fn() }));

vi.mock('@xyflow/react', () => ({
  Background: () => <div data-testid="xyflow-background" />,
  Controls: () => <div data-testid="xyflow-controls" />,
  ReactFlow: ({
    nodes,
    children,
    defaultViewport,
    onNodeClick,
    onViewportChange,
  }: {
    nodes: Array<{ id: string; data: { label: string } }>;
    children: React.ReactNode;
    defaultViewport?: { x: number; y: number; zoom: number };
    onNodeClick?: (event: unknown, node: { id: string }) => void;
    onViewportChange?: (viewport: { x: number; y: number; zoom: number }) => void;
  }) => (
    <div
      data-testid="dialogue-flow"
      data-default-viewport={JSON.stringify(defaultViewport ?? null)}
    >
      <button type="button" onClick={() => onViewportChange?.({ x: 25, y: 40, zoom: 1.5 })}>
        Move Viewport
      </button>
      {nodes.map((node) => (
        <button key={node.id} onClick={() => onNodeClick?.({}, node)}>
          {node.data.label}
        </button>
      ))}
      {children}
    </div>
  ),
}));

vi.mock('@/preview/DerivedPreviewPane', () => ({
  DerivedPreviewPane: ({
    previewDocument,
    root,
    hostPolicy,
    onLease,
    onFocusedDocumentApplied,
  }: {
    previewDocument?: { kind: string; data: { selectedBlockId?: string | null } };
    root?: PreviewRootKey;
    hostPolicy?: string;
    onLease?: (lease: PreviewHostLease | null) => void;
    onFocusedDocumentApplied?: (result: AppliedPreviewDocumentResult) => void;
  }) => {
    useEffect(() => {
      if (!root) return;
      const lease = {
        send: (
          command: (controller: { setFocusedPreviewSampleTime: typeof speechHost.sample }) => void,
        ) => Promise.resolve(command({ setFocusedPreviewSampleTime: speechHost.sample })),
      } as unknown as PreviewHostLease;
      onLease?.(lease);
      onFocusedDocumentApplied?.({
        disposition: 'applied',
        projectInstanceId: 'fixture',
        kind: root.kind,
        recordId: root.recordId,
        revision: `sha256:${'0'.repeat(64)}`,
        resourceStageGeneration: 1,
        sampleGeneration: 9,
      });
      return () => {
        onLease?.(null);
        speechHost.release();
      };
    }, [onFocusedDocumentApplied, onLease, root]);
    return root ? (
      <div data-testid="dialogue-speech-preview" data-policy={hostPolicy} />
    ) : (
      <div
        data-kind={previewDocument?.kind}
        data-selected-block={previewDocument?.data.selectedBlockId ?? ''}
        data-testid="dialogue-derived-preview"
      />
    );
  },
}));

vi.mock('@/components/source/SourceEditor', () => ({
  SourceEditor: ({
    value,
    onChange,
    className,
  }: {
    value: string;
    onChange?: (value: string) => void;
    className?: string;
  }) => (
    <textarea
      className={className}
      value={value}
      onChange={(event) => onChange?.(event.currentTarget.value)}
    />
  ),
}));

const tab: WorkbenchTab = {
  id: 'tab:dialogue-detail:dialogues:intro',
  title: 'Intro',
  editorType: 'dialogue-detail',
  resource: {
    kind: 'record',
    stableId: 'record:dialogues:intro',
    collection: 'dialogues',
    entityId: 'intro',
  },
};

beforeEach(() => {
  useCommandStore.getState().resetCommandHistory();
  useProjectStore.getState().clearProject();
  usePendingInputStore.getState().resetPendingInputs();
  useDraftDirtyStore.getState().resetDraftDirty();
  clearWorkbenchTabStates();
});

function loadDialogue() {
  const project = createAuthoringProject();
  project.dialogues.intro = { id: 'intro', label: 'Intro', data: defaultDialogueData('Intro') };
  admitNativeRendererCommandFixture(project);
}

describe('DialogueEditor', () => {
  it('authors a Stage Camera cue with the shared Scene controls and Undo', async () => {
    const project = createAuthoringProject();
    const lens = { projection: 'canvas-2d' } as never;
    const view = { compositionInstances: [], terminal: ['wide'] };
    const wall = defaultStageData();
    wall.space = 'canvas-2d';
    wall.nodes = [{ id: 'wide', camera: lens }, { id: 'close', camera: lens }, { id: 'prop' }];
    wall.outputs = [
      { id: 'main-view', camera: view, target: { kind: 'viewport' } },
    ] as unknown as typeof wall.outputs;
    project.stages.wall = { id: 'wall', label: 'Wall', data: wall };
    project.sessionStages = [
      { slotId: 'main', stage: { $ref: { collection: 'stages', id: 'wall' } } },
    ];
    project.dialogues.intro = { id: 'intro', label: 'Intro', data: defaultDialogueData('Intro') };
    admitNativeRendererCommandFixture(project);
    render(<DialogueEditor tab={tab} />);
    const read = () => {
      const block = useProjectStore.getState().admittedProject!.dialogues.intro!.data.blocks[0]!;
      if (block.type !== 'sequence' || block.segments[0]?.type !== 'line')
        throw new Error('Expected default Dialogue line.');
      return block.segments[0].cues.find((cue) => cue.kind === 'set-stage-camera');
    };
    fireEvent.click(screen.getByRole('button', { name: 'Add Stage Camera' }));
    await waitFor(() =>
      expect(read()).toMatchObject({
        owner: 'runtime-session',
        target: { slotId: 'main' },
        selectionOwner: 'invocation',
        camera: view,
      }),
    );
    const added = structuredClone(read()!);
    expect(added.position).not.toHaveProperty('end');

    (await screen.findByRole('combobox', { name: 'Camera' })).focus();
    await userEvent.keyboard('{ArrowDown}');
    expect(screen.queryByRole('option', { name: 'prop' })).toBeNull();
    await userEvent.click(await screen.findByRole('option', { name: 'close' }));
    await waitFor(() =>
      expect(read()).toEqual({
        ...added,
        camera: { compositionInstances: [], terminal: ['close'] },
      }),
    );
    await act(async () => {
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
    });
    expect(read()).toEqual(added);
    await act(async () => {
      expect((await useCommandStore.getState().redoAsync()).ok).toBe(true);
    });
    expect(read()).toMatchObject({ camera: { terminal: ['close'] } });
  });

  it('pairs a voiced Line waveform with a resident speech preview and releases it on close', async () => {
    speechHost.sample.mockClear();
    speechHost.release.mockClear();
    const project = createAuthoringProject();
    const data = defaultDialogueData('Intro');
    const block = data.blocks[0]!;
    if (block.type !== 'sequence' || block.segments[0]?.type !== 'line')
      throw new Error('Expected default Dialogue line.');
    block.segments[0].cues.push({
      id: 'read',
      kind: 'voice',
      position: { start: 0, order: 0 },
      asset: { $ref: { collection: 'assets', id: 'read' } },
      pausePolicy: 'gameplay',
      gain: 1,
      pan: 0,
      waitForCompletion: false,
      skipBehavior: 'stop',
    });
    project.assets.read = {
      id: 'read',
      label: 'Reading',
      data: {
        kind: 'audio',
        source: { type: 'project-file', path: 'audio/read.wav' },
        imageMetadata: null,
        aliases: [],
      },
    };
    project.dialogues.intro = { id: 'intro', label: 'Intro', data };
    admitNativeRendererCommandFixture(project);
    const view = render(<DialogueEditor tab={tab} />);
    expect(screen.getByTestId('dialogue-derived-preview')).toHaveAttribute(
      'data-kind',
      'dialogue-preview',
    );
    expect(screen.getByTestId('dialogue-speech-preview')).toHaveAttribute(
      'data-policy',
      'dedicated-while-active',
    );
    await waitFor(() =>
      expect(speechHost.sample).toHaveBeenLastCalledWith(
        9,
        expect.any(Number),
        0,
        undefined,
        undefined,
        'ordinary',
        undefined,
        { voice: null, expressions: [] },
      ),
    );
    const waveform = within(screen.getByTestId('speech-waveform-editor'));
    const user = userEvent.setup();
    waveform.getByRole('combobox', { name: 'Reveal mode' }).focus();
    await user.keyboard('{ArrowDown}');
    await user.click(await screen.findByRole('option', { name: 'Click-ahead' }));
    const lane = waveform.getByRole('slider', { name: 'Scrub speech playhead' });
    vi.spyOn(lane, 'getBoundingClientRect').mockReturnValue(new DOMRect(0, 0, 100, 80));
    fireEvent.pointerDown(lane, { button: 0, clientX: 40 });
    fireEvent.pointerUp(lane, { button: 0, clientX: 40 });
    await waitFor(() =>
      expect(speechHost.sample).toHaveBeenLastCalledWith(
        9,
        expect.any(Number),
        400,
        undefined,
        undefined,
        'click-ahead',
        undefined,
        { voice: null, expressions: [] },
      ),
    );
    view.unmount();
    expect(speechHost.release).toHaveBeenCalledTimes(1);
  });

  it('adds and edits a Model Clip cue without losing the cue identity or scheduling', async () => {
    const project = createAuthoringProject();
    project.dialogues.intro = { id: 'intro', label: 'Intro', data: defaultDialogueData('Intro') };
    admitNativeRendererCommandFixture(project);
    render(<DialogueEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'Add Model playback' }));
    const read = () => {
      const block = useProjectStore.getState().admittedProject!.dialogues.intro!.data.blocks[0]!;
      if (block.type !== 'sequence' || block.segments[0]?.type !== 'line')
        throw new Error('Expected default Dialogue line.');
      return block.segments[0].cues.find((cue) => cue.kind === 'model-playback');
    };
    await waitFor(() => expect(read()?.action).toBe('stop'));
    const original = structuredClone(read()!);
    fireEvent.change(screen.getByLabelText('Stage mount slot'), { target: { value: 'world' } });
    fireEvent.change(screen.getByLabelText('Stage Node address'), { target: { value: 'cabinet' } });
    fireEvent.change(screen.getByLabelText('Action', { exact: true }), {
      target: { value: 'play' },
    });
    fireEvent.change(screen.getByLabelText('Model Clip binding or name'), {
      target: { value: 'open' },
    });
    await waitFor(() =>
      expect(read()).toMatchObject({
        id: original.id,
        position: original.position,
        action: 'play',
        clip: 'open',
        target: { slotId: 'world', address: { compositionInstances: [], terminal: ['cabinet'] } },
      }),
    );
    await act(async () => {
      projectEdits.endFieldSession('/dialogues/intro/data/blocks');
      expect(await projectEdits.flushField('/dialogues/intro/data/blocks')).toBe(true);
      expect((await projectEdits.undo()).ok).toBe(true);
    });
    // The cue add and edit can share a field-edit session. Redo must restore
    // the final acknowledged command, including its scheduling identity.
    await act(async () => expect((await projectEdits.redo()).ok).toBe(true));
    expect(read()).toMatchObject({
      id: original.id,
      position: original.position,
      action: 'play',
      clip: 'open',
    });
  });

  it('authors a Voice cue Spatial Binding and its acoustic settings', async () => {
    const project = createAuthoringProject();
    project.assets.bark = {
      id: 'bark',
      label: 'Bark',
      data: {
        kind: 'audio',
        source: { type: 'project-file', path: 'assets/audio/bark.ogg' },
        aliases: [],
        extension: '.ogg',
        imageMetadata: null,
      },
    };
    project.characters.iris = { id: 'iris', label: 'Iris', data: defaultCharacterData('Iris') };
    project.dialogues.intro = { id: 'intro', label: 'Intro', data: defaultDialogueData('Intro') };
    admitNativeRendererCommandFixture(project);
    render(<DialogueEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'Add Voice' }));
    const cue = () => {
      const block = (useProjectStore.getState().document as typeof project).dialogues.intro!.data
        .blocks[0]!;
      if (block.type !== 'sequence' || block.segments[0]?.type !== 'line')
        throw new Error('Expected default Dialogue line.');
      return block.segments[0].cues[0];
    };
    const user = userEvent.setup();
    const choose = async (label: string, name: string) => {
      await user.click(await screen.findByLabelText(label));
      await user.click(await screen.findByRole('option', { name }));
    };
    await choose('Spatial Binding', 'Character presentation');
    await waitFor(() =>
      expect(cue()).toMatchObject({
        spatialBinding: {
          kind: 'character-presentation',
          actor: {
            kind: 'character',
            character: { $ref: { collection: 'characters', id: 'iris' } },
          },
        },
      }),
    );
    await choose('Spatial mode', 'Distance and cone');
    await waitFor(() => expect(cue()).toMatchObject({ spatialBinding: { mode: 'spatial' } }));
    await choose('Spatial Binding', 'Fixed pan only');
    await waitFor(() => expect(cue()).not.toHaveProperty('spatialBinding'));
  });

  it('adds an Expression span over selected words and moves it in separate Undo steps', async () => {
    const project = createAuthoringProject();
    project.characters.iris = { id: 'iris', label: 'Iris', data: defaultCharacterData('Iris') };
    const data = defaultDialogueData('Intro');
    data.defaultSpeaker = { $ref: { collection: 'characters', id: 'iris' } };
    const block = data.blocks[0]!;
    if (block.type !== 'sequence' || block.segments[0]?.type !== 'line')
      throw new Error('Expected default Dialogue line.');
    block.segments[0].text = {
      source: { kind: 'inline', text: '[b]Hello[/b] world' },
      markup: 'active-text',
    };
    project.dialogues.intro = { id: 'intro', label: 'Intro', data };
    admitNativeRendererCommandFixture(project);
    render(<DialogueEditor tab={tab} />);
    const cues = () => {
      const current = (useProjectStore.getState().document as typeof project).dialogues.intro!.data
        .blocks[0]!;
      if (current.type !== 'sequence' || current.segments[0]?.type !== 'line')
        throw new Error('Expected default Dialogue line.');
      return current.segments[0].cues;
    };
    const text = screen.getByRole('textbox', { name: 'Line text with cues' });
    expect(text.textContent).toBe('Hello world');
    fireEvent.keyDown(text, { key: 'ArrowRight', ctrlKey: true, shiftKey: true });
    fireEvent.click(screen.getByRole('button', { name: 'Add Expression' }));
    await waitFor(() =>
      expect(cues()).toEqual([
        {
          id: 'expression-cue',
          kind: 'speaker-expression',
          position: { start: 0, end: 5, order: 0 },
          expressionId: 'neutral',
        },
      ]),
    );
    fireEvent.keyDown(
      screen.getByRole('slider', { name: 'End of Expression cue expression-cue' }),
      { key: 'ArrowRight' },
    );
    await waitFor(() => expect(cues()[0]!.position).toMatchObject({ start: 0, end: 6 }));
    await act(async () => expect((await projectEdits.undo()).ok).toBe(true));
    expect(cues()[0]!.position).toMatchObject({ start: 0, end: 5 });

    const fade = screen.getByLabelText('Fade in (ms)');
    fireEvent.change(fade, { target: { value: '120' } });
    await waitFor(() => expect(cues()[0]).toMatchObject({ fadeInMs: 120 }));
    // A point changes the durable Expression, so it cannot keep the fade.
    fireEvent.change(screen.getByLabelText('End'), { target: { value: '' } });
    await waitFor(() => expect(cues()[0]).not.toHaveProperty('fadeInMs'));
    expect(cues()[0]!.position).not.toHaveProperty('end');
  });

  it('authors Voice cue ducking opt-out and restores the implicit default', async () => {
    const project = createAuthoringProject();
    project.assets.bark = {
      id: 'bark',
      label: 'Bark',
      data: {
        kind: 'audio',
        source: { type: 'project-file', path: 'assets/audio/bark.ogg' },
        aliases: [],
        extension: '.ogg',
        imageMetadata: null,
      },
    };
    project.dialogues.intro = { id: 'intro', label: 'Intro', data: defaultDialogueData('Intro') };
    admitNativeRendererCommandFixture(project);
    render(<DialogueEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'Add Voice' }));
    const toggle = await screen.findByRole('switch', { name: 'Duck Music and Ambience' });
    const cue = () => {
      const block = (useProjectStore.getState().document as typeof project).dialogues.intro!.data
        .blocks[0]!;
      if (block.type !== 'sequence' || block.segments[0]?.type !== 'line')
        throw new Error('Expected default Dialogue line.');
      return block.segments[0].cues[0];
    };
    expect(toggle).toHaveAttribute('aria-checked', 'true');
    fireEvent.click(toggle);
    await waitFor(() => expect(cue()).toMatchObject({ kind: 'voice', duck: false }));
    fireEvent.click(toggle);
    await waitFor(() => expect(cue()).not.toHaveProperty('duck'));
    await act(async () => {
      projectEdits.endFieldSession('/dialogues/intro/data/blocks');
      expect(await projectEdits.flushField('/dialogues/intro/data/blocks')).toBe(true);
    });
    const offset = screen.getByLabelText('Playback start (ms)');
    fireEvent.change(offset, { target: { value: '125' } });
    fireEvent.blur(offset);
    await waitFor(() => expect(cue()).toMatchObject({ startMs: 125 }));
    await act(async () => expect((await projectEdits.undo()).ok).toBe(true));
    expect(cue()).not.toHaveProperty('startMs');
    await act(async () => expect((await projectEdits.redo()).ok).toBe(true));
    expect(cue()).toMatchObject({ startMs: 125 });
  });

  it('authors an Audio Filter cue and preserves it while editing Stage presentation', async () => {
    loadDialogue();
    render(<DialogueEditor tab={tab} />);
    const cues = () => {
      const document = useProjectStore.getState().document as {
        dialogues: { intro: { data: ReturnType<typeof defaultDialogueData> } };
      };
      const block = document.dialogues.intro.data.blocks[0]!;
      if (block.type !== 'sequence' || block.segments[0]?.type !== 'line')
        throw new Error('Expected default Dialogue line.');
      return block.segments[0].cues;
    };
    fireEvent.click(screen.getByRole('button', { name: 'Add Audio Filter' }));
    await waitFor(() =>
      expect(cues()).toEqual([
        expect.objectContaining({ kind: 'audio-filter', filterKind: 'low-pass' }),
      ]),
    );
    const cutoff = screen.getByLabelText('Cutoff (Hz)');
    fireEvent.change(cutoff, { target: { value: '350' } });
    fireEvent.blur(cutoff);
    await waitFor(() => expect(cues()[0]).toMatchObject({ params: { cutoffHz: 350 } }));
    fireEvent.click(screen.getByText('Add Stage Slot'));
    await waitFor(() => expect(screen.getByText('Add Stage mutation')).not.toBeDisabled());
    fireEvent.click(screen.getByText('Add Stage mutation'));
    await waitFor(() =>
      expect(cues()).toEqual(
        expect.arrayContaining([
          expect.objectContaining({
            kind: 'audio-filter',
            params: { cutoffHz: 350, order: 2, wet: 1 },
          }),
          expect.objectContaining({ kind: 'stage' }),
        ]),
      ),
    );
  });
  it('authors optional Dialogue Window configuration and line metadata without losing sibling data', async () => {
    const source = createAuthoringProject();
    source.dialogues.intro = { id: 'intro', label: 'Intro', data: defaultDialogueData('Intro') };
    source.layouts.vn = { id: 'vn', label: 'VN layout', data: defaultLayoutData('VN layout') };
    admitNativeRendererCommandFixture(source);
    const current = () =>
      (useProjectStore.getState().document as typeof source).dialogues.intro!.data;
    const view = render(<DialogueEditor tab={tab} />);
    const window = within(
      view.container.querySelector('[data-workbench-anchor="dialogue.window"]') as HTMLElement,
    );
    fireEvent.change(window.getByLabelText('Dialogue Layout override'), {
      target: { value: 'vn' },
    });
    fireEvent.change(window.getByLabelText('Presentation mode'), { target: { value: 'nvl' } });
    fireEvent.change(window.getByLabelText('Window policy'), { target: { value: 'append' } });
    fireEvent.click(window.getByRole('switch', { name: 'Include choices in window' }));
    fireEvent.change(window.getByLabelText('Maximum window entries'), { target: { value: '25' } });
    await waitFor(() =>
      expect(current()).toMatchObject({
        layout: { $ref: { collection: 'layouts', id: 'vn' } },
        presentationMode: 'nvl',
        windowPolicy: 'append',
        includeChoicesInWindow: true,
        maxWindowEntries: 25,
      }),
    );
    const lineMeta = screen.getAllByLabelText('Window metadata (JSON object)').at(-1)!;
    fireEvent.change(lineMeta, { target: { value: '{"channel":"narration"}' } });
    fireEvent.blur(lineMeta);
    await waitFor(() => {
      const block = current().blocks[0];
      expect(block?.type === 'sequence' ? block.segments[0] : null).toMatchObject({
        meta: { channel: 'narration' },
      });
    });
    fireEvent.change(window.getByLabelText('Window policy'), { target: { value: '' } });
    await waitFor(() => expect(current()).not.toHaveProperty('windowPolicy'));
    expect(current()).toMatchObject({ presentationMode: 'nvl', maxWindowEntries: 25 });
  });

  it('authors Dialogue line seen identity and window/rollback boundaries through native patches', async () => {
    loadDialogue();
    render(<DialogueEditor tab={tab} />);
    fireEvent.change(screen.getByLabelText('Seen key (optional)'), {
      target: { value: 'intro-narration' },
    });
    fireEvent.click(screen.getByRole('switch', { name: 'Block rollback' }));
    fireEvent.click(screen.getByRole('switch', { name: 'Clear Dialogue window before line' }));
    const current = () => {
      const document = useProjectStore.getState().document as ReturnType<
        typeof createAuthoringProject
      >;
      const block = document.dialogues.intro!.data.blocks[0];
      return block?.type === 'sequence' ? block.segments[0] : undefined;
    };
    await waitFor(() =>
      expect(current()).toMatchObject({
        seenKey: 'intro-narration',
        blockRollback: true,
        clearWindow: true,
      }),
    );
    fireEvent.change(screen.getByLabelText('Seen key (optional)'), { target: { value: '' } });
    await waitFor(() => expect(current()).not.toHaveProperty('seenKey'));
  });

  it('keeps inline Dialogue source typing and sibling metadata immediate during held native work', async () => {
    loadDialogue();
    const held = holdFirstNativeProjectPatch();
    const view = render(<DialogueEditor tab={tab} />);
    const source = view.container.querySelector<HTMLTextAreaElement>('textarea')!;
    expect(source).not.toBeNull();
    fireEvent.change(source, { target: { value: 'Hello' } });
    expect(source).toHaveValue('Hello');
    await waitFor(() => expect(held.isHeld()).toBe(true));

    for (const raw of ['Hello world', 'Hello wor', 'Hello scene!']) {
      fireEvent.change(source, { target: { value: raw } });
      expect(source).toHaveValue(raw);
    }
    const name = screen.getByDisplayValue('Intro');
    fireEvent.change(name, { target: { value: 'Intro renamed' } });
    expect(name).toHaveValue('Intro renamed');
    await act(async () => held.release());
    await waitFor(() => {
      const data = (
        useProjectStore.getState().document as {
          dialogues: { intro: { data: ReturnType<typeof defaultDialogueData> } };
        }
      ).dialogues.intro.data;
      expect(data.displayName).toBe('Intro renamed');
      const segment = data.blocks[0]?.type === 'sequence' ? data.blocks[0].segments[0] : null;
      expect(
        segment?.type === 'line' &&
          segment.text.source.kind === 'inline' &&
          segment.text.source.text,
      ).toBe('Hello scene!');
    });
    expect(source).toHaveValue('Hello scene!');
    await act(async () => expect(await projectEdits.flush('record:dialogues:intro')).toBe(true));
    const result = await saveActiveSaveUnit('record:dialogues:intro');
    expect(result.success).toBe(true);
  });

  it('reuses the native grouped history for Dialogue text Undo and Redo', async () => {
    loadDialogue();
    render(<DialogueEditor tab={tab} />);
    const name = screen.getByDisplayValue('Intro');
    fireEvent.change(name, { target: { value: 'Intro editing' } });
    fireEvent.change(name, { target: { value: 'Intro edited' } });
    await act(async () => expect(await projectEdits.flush('record:dialogues:intro')).toBe(true));
    await act(async () => expect((await projectEdits.undo()).ok).toBe(true));
    expect(name).toHaveValue('Intro');
    await act(async () => expect((await projectEdits.redo()).ok).toBe(true));
    expect(name).toHaveValue('Intro edited');
  });

  it('keeps Dialogue typing and independently edited block label under 1 second held native patch', async () => {
    loadDialogue();
    const held = holdFirstNativeProjectPatch();
    render(<DialogueEditor tab={tab} />);
    const name = screen.getByDisplayValue('Intro');
    fireEvent.change(name, { target: { value: 'Intro 1' } });
    await waitFor(() => expect(held.isHeld()).toBe(true));
    for (const text of ['Intro 12', 'Intro 123', 'Intro 12', 'Intro pasted']) {
      fireEvent.change(name, { target: { value: text } });
      expect(name).toHaveValue(text);
    }
    const blockLabel = screen.getByDisplayValue('Sequence');
    fireEvent.change(blockLabel, { target: { value: 'First conversation' } });
    expect(blockLabel).toHaveValue('First conversation');
    await new Promise((resolve) => setTimeout(resolve, 1000));
    expect(name).toHaveValue('Intro pasted');
    expect(blockLabel).toHaveValue('First conversation');
    await act(async () => held.release());
    await waitFor(() => {
      const document = useProjectStore.getState().document as {
        dialogues: { intro: { data: ReturnType<typeof defaultDialogueData> } };
      };
      expect(document.dialogues.intro.data.displayName).toBe('Intro pasted');
      expect(document.dialogues.intro.data.blocks[0]?.label).toBe('First conversation');
    });
    const nativePaths = vi
      .mocked(window.noveltea.nativeProjectPatch)
      .mock.calls.flatMap((call) => call[2].map((patch) => patch.path));
    expect(nativePaths).toContain('/dialogues/intro/data/blocks/0/label');
    expect(nativePaths).not.toContain('/dialogues/intro/data/blocks');
    expect(vi.mocked(window.noveltea.nativeProjectPatch).mock.calls.length).toBeLessThanOrEqual(4);
  }, 15000);
  it('uses command-backed block and choice editing without serializing editor selection', async () => {
    loadDialogue();
    render(<DialogueEditor tab={tab} />);

    fireEvent.change(screen.getByDisplayValue('Intro'), {
      target: { value: 'Intro Conversation' },
    });
    await waitFor(() =>
      expect(useProjectStore.getState().document).toMatchObject({
        dialogues: { intro: { data: { displayName: 'Intro Conversation' } } },
      }),
    );

    fireEvent.click(screen.getAllByText('Add choice')[0]!);
    await waitFor(() =>
      expect(useProjectStore.getState().document).toMatchObject({
        dialogues: {
          intro: {
            data: {
              blocks: [
                expect.anything(),
                expect.objectContaining({ id: 'choice', type: 'choice' }),
              ],
            },
          },
        },
      }),
    );

    // The native patch is acknowledged before the selected block's local
    // inspector state catches up to the newly added graph node.
    fireEvent.click(screen.getByRole('button', { name: /^Choice$/i }));
    await waitFor(() =>
      expect(screen.getByRole('heading', { name: 'Choices' })).toBeInTheDocument(),
    );
    expect(screen.getByText('Delete choice 1')).toBeDisabled();
    fireEvent.click(screen.getAllByText('Add choice').at(-1)!);
    await waitFor(() => {
      const projectDocument = useProjectStore.getState().document as {
        dialogues: { intro: { data: ReturnType<typeof defaultDialogueData> } };
      };
      expect(projectDocument.dialogues.intro.data.edges).toHaveLength(2);
      expect(
        projectDocument.dialogues.intro.data.edges.every(
          (edge) => edge.kind === 'choice' && edge.fromBlockId === 'choice',
        ),
      ).toBe(true);
    });

    const blockIdInput = screen.getByLabelText('Block ID');
    fireEvent.change(blockIdInput, { target: { value: 'decision' } });
    fireEvent.blur(blockIdInput);
    await waitFor(() => {
      const projectDocument = useProjectStore.getState().document as {
        dialogues: { intro: { data: ReturnType<typeof defaultDialogueData> } };
      };
      expect(
        projectDocument.dialogues.intro.data.blocks.some((block) => block.id === 'decision'),
      ).toBe(true);
      expect(
        projectDocument.dialogues.intro.data.edges.every((edge) => edge.fromBlockId === 'decision'),
      ).toBe(true);
    });

    const document = useProjectStore.getState().document as {
      dialogues: { intro: { data: Record<string, unknown> } };
    };
    expect(document.dialogues.intro.data).not.toHaveProperty('preview');
    expect(document.dialogues.intro.data).not.toHaveProperty('graph');
    expect(useCommandStore.getState().history.entries.at(-1)?.type).toBe('dialogue.replaceData');
  });

  it('authors Dialogue Stage and Media Slots plus retained line mutations', async () => {
    loadDialogue();
    render(<DialogueEditor tab={tab} />);

    fireEvent.click(screen.getByText('Add Stage Slot'));
    await waitFor(() =>
      expect(
        (
          useProjectStore.getState().document as {
            dialogues: { intro: { data: ReturnType<typeof defaultDialogueData> } };
          }
        ).dialogues.intro.data.stageSlots,
      ).toHaveLength(1),
    );
    fireEvent.click(screen.getByText('Add Media Slot'));
    await waitFor(() => {
      const document = useProjectStore.getState().document as {
        dialogues: { intro: { data: ReturnType<typeof defaultDialogueData> } };
      };
      expect(document.dialogues.intro.data.stageSlots).toEqual([
        expect.objectContaining({ id: 'stage', speakerSync: true, initial: null }),
      ]);
      expect(document.dialogues.intro.data.mediaSlots).toEqual([
        expect.objectContaining({ id: 'media', visible: true, initial: null }),
      ]);
    });

    fireEvent.click(screen.getByText('Add Stage mutation'));
    await waitFor(() => {
      const data = (
        useProjectStore.getState().document as {
          dialogues: { intro: { data: ReturnType<typeof defaultDialogueData> } };
        }
      ).dialogues.intro.data;
      expect(
        data.blocks[0]?.type === 'sequence' &&
          data.blocks[0].segments[0]?.type === 'line' &&
          data.blocks[0].segments[0].cues.length,
      ).toBe(1);
    });
    fireEvent.click(screen.getByText('Add Media mutation'));
    await waitFor(() => {
      const document = useProjectStore.getState().document as {
        dialogues: { intro: { data: ReturnType<typeof defaultDialogueData> } };
      };
      const block = document.dialogues.intro.data.blocks[0]!;
      if (block.type !== 'sequence' || block.segments[0]?.type !== 'line')
        throw new Error('Expected default Dialogue line.');
      expect(block.segments[0].cues).toEqual([
        expect.objectContaining({
          kind: 'stage',
          mutation: { slotId: 'stage', action: 'update' },
        }),
        expect.objectContaining({
          kind: 'media',
          mutation: { slotId: 'media', action: 'update' },
        }),
      ]);
    });

    const cues = () => {
      const document = useProjectStore.getState().document as {
        dialogues: { intro: { data: ReturnType<typeof defaultDialogueData> } };
      };
      const block = document.dialogues.intro.data.blocks[0]!;
      if (block.type !== 'sequence' || block.segments[0]?.type !== 'line')
        throw new Error('Expected default Dialogue line.');
      return block.segments[0].cues;
    };
    fireEvent.change(screen.getByLabelText('Expression weight'), { target: { value: '0.4' } });
    await waitFor(() =>
      expect(cues()[0]).toMatchObject({
        mutation: { slotId: 'stage', action: 'update', weight: 0.4 },
      }),
    );
    // Rebuilding the line from the presentation controls must keep a speaker cue's weight.
    fireEvent.change(screen.getByLabelText('Speaker expression override'), {
      target: { value: 'smile' },
    });
    // The cue inspector, the presentation controls and the Stage mutation each have one.
    await waitFor(() => expect(screen.getAllByLabelText('Expression weight')).toHaveLength(3));
    fireEvent.change(screen.getAllByLabelText('Expression weight')[0]!, {
      target: { value: '0.6' },
    });
    fireEvent.change(screen.getAllByLabelText('Expression weight')[2]!, {
      target: { value: '' },
    });
    await waitFor(() => {
      expect(cues().find((cue) => cue.kind === 'speaker-expression')).toMatchObject({
        expressionId: 'smile',
        weight: 0.6,
      });
      expect(cues().find((cue) => cue.kind === 'stage')).toMatchObject({
        mutation: { slotId: 'stage', action: 'update' },
      });
    });
    expect(useCommandStore.getState().history.entries.at(-1)?.type).toBe('project.applyPatch');
  });

  it('captures and restores graph, selection, preview, and layout state in the editor boundary', async () => {
    loadDialogue();
    const view = render(<DialogueEditor tab={tab} />);
    const scrollContainer = view.container.querySelector<HTMLElement>(
      '[data-dialogue-editor-scroll]',
    )!;
    scrollContainer.scrollTop = 180;
    scrollContainer.scrollLeft = 8;
    fireEvent.click(screen.getByText('Move Viewport'));

    captureWorkbenchTabState(tab.id);
    expect(useWorkbenchTabStateStore.getState().tabStatesById[tab.id]).toMatchObject({
      schema: 'noveltea.editor.tab-state.dialogue',
      payload: {
        scroll: { scrollTop: 180, scrollLeft: 8 },
        graphViewport: { x: 25, y: 40, zoom: 1.5 },
        selectedBlockId: 'start',
        graphPositions: { start: { x: 0, y: 0 } },
      },
    });

    view.unmount();
    setWorkbenchTabState(tab.id, {
      schema: 'noveltea.editor.tab-state.dialogue',
      payload: {
        scroll: { scrollTop: 72, scrollLeft: 5 },
        graphViewport: { x: 9, y: 12, zoom: 0.75 },
        selectedBlockId: 'start',
        selectedSegmentId: 'line-1',
        graphPositions: { start: { x: 40, y: 60 } },
        previewBackground: 'checker',
      },
    });

    const restored = render(<DialogueEditor tab={tab} />);
    await waitFor(() =>
      expect(screen.getByTestId('dialogue-flow')).toHaveAttribute(
        'data-default-viewport',
        JSON.stringify({ x: 9, y: 12, zoom: 0.75 }),
      ),
    );
    await waitFor(() =>
      expect(
        restored.container.querySelector<HTMLElement>('[data-dialogue-editor-scroll]')?.scrollTop,
      ).toBe(72),
    );
    expect(
      restored.container.querySelector<HTMLElement>('[data-dialogue-editor-scroll]')?.scrollLeft,
    ).toBe(5);
  });

  it('authors Line Interrupt declarations, manualAdvance, Statement Navigation, and return-from-interrupt', async () => {
    loadDialogue();
    render(<DialogueEditor tab={tab} />);
    const interruptsSection = await screen.findByText('Line Interrupts');
    const container = interruptsSection.closest('section')!;
    fireEvent.click(within(container).getByRole('switch'));
    await waitFor(() =>
      expect(
        (
          useProjectStore.getState().document as {
            dialogues: { intro: { data: { manualAdvance?: boolean } } };
          }
        ).dialogues.intro.data.manualAdvance,
      ).toBe(true),
    );
    fireEvent.click(within(container).getByRole('button', { name: 'Add interrupt' }));
    await waitFor(() =>
      expect(
        (
          useProjectStore.getState().document as {
            dialogues: { intro: { data: { interrupts?: unknown[] } } };
          }
        ).dialogues.intro.data.interrupts,
      ).toHaveLength(1),
    );
    fireEvent.click(screen.getByRole('button', { name: 'Add return-from-interrupt' }));
    await waitFor(() =>
      expect(
        (
          useProjectStore.getState().document as {
            dialogues: {
              intro: {
                data: {
                  blocks: Array<{ id: string; segments?: Array<{ type: string }> }>;
                };
              };
            };
          }
        ).dialogues.intro.data.blocks
          .find((block) => block.id === 'start')
          ?.segments?.some((segment) => segment.type === 'return-from-interrupt'),
      ).toBe(true),
    );
  });
});
