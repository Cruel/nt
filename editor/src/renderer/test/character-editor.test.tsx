import {
  admitNativeRendererCommandFixture,
  holdFirstNativeProjectPatch,
} from '../test-support/native-acknowledged-command-fixture';
import { beforeEach, describe, expect, it, vi } from 'vite-plus/test';
import { act, fireEvent, render, screen, waitFor, within } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { CharacterEditor } from '@/editors/characters/CharacterEditor';
import { useCommandStore } from '@/commands/command-store';
import { projectEdits } from '@/commands/project-editing';
import { useProjectStore } from '@/project/project-store';
import {
  captureWorkbenchTabState,
  clearWorkbenchTabStates,
  useWorkbenchTabStateStore,
} from '@/workbench/workbench-tab-state';
import type { WorkbenchTab } from '@/workbench/workbench-types';
import {
  createAuthoringProject,
  isAuthoringProject,
} from '../../shared/project-schema/authoring-project';
import {
  defaultCharacterData,
  parseCharacterData,
} from '../../shared/project-schema/authoring-characters';
import { defaultRoomData } from '../../shared/project-schema/authoring-rooms';
import type { CharacterPreviewInputs } from '../../shared/focused-preview-contracts';
import { createCharacterProfile } from '@/project/character-operations';

vi.mock('@/preview/DerivedPreviewPane', () => ({
  DerivedPreviewPane: ({
    root,
    inputs,
  }: {
    root?: { kind: string };
    inputs?: CharacterPreviewInputs;
  }) => (
    <div
      data-testid="character-derived-preview"
      data-preview-kind={root?.kind ?? 'legacy'}
      data-inputs={JSON.stringify(inputs)}
    />
  ),
}));

const tab: WorkbenchTab = {
  id: 'tab:character-detail:characters:iris',
  title: 'Iris',
  editorType: 'character-detail',
  resource: {
    kind: 'record',
    stableId: 'record:characters:iris',
    collection: 'characters',
    entityId: 'iris',
  },
};

beforeEach(() => {
  useCommandStore.getState().resetCommandHistory();
  useProjectStore.getState().clearProject();
  clearWorkbenchTabStates();
});

describe('CharacterEditor', () => {
  it('creates a Model profile and routes the selected default to native preview', async () => {
    const project = createAuthoringProject();
    project.characters.iris = { id: 'iris', label: 'Iris', data: defaultCharacterData('Iris') };
    project.assets.hero = {
      id: 'hero',
      label: 'Hero',
      data: {
        kind: 'model',
        source: { type: 'project-file', path: 'assets/models/hero.glb' },
        aliases: [],
        imageMetadata: null,
      },
    };
    admitNativeRendererCommandFixture(project);
    Object.defineProperty(window.noveltea, 'nativeProjectInspectModelAsset', {
      configurable: true,
      value: vi.fn(async () => ({
        ok: true,
        diagnostics: [],
        model: {
          sourceRevision: 'sha256:' + 'a'.repeat(64),
          defaultScene: 0,
          scenes: [{ name: 'Main', roots: [] }],
          nodes: [],
          clips: [],
          cameras: [],
          materials: [],
          images: [],
          dependencies: [],
          bindings: [],
        },
      })),
    });
    render(<CharacterEditor tab={tab} />);
    expect(screen.getByTestId('character-derived-preview')).toHaveAttribute(
      'data-preview-kind',
      'legacy',
    );
    fireEvent.change(screen.getByLabelText('New profile type'), { target: { value: 'model-3d' } });
    await waitFor(() => expect(screen.getByRole('button', { name: 'Add Profile' })).toBeEnabled());
    fireEvent.click(screen.getByRole('button', { name: 'Add Profile' }));
    const read = () =>
      parseCharacterData(useProjectStore.getState().admittedProject!.characters.iris!.data)!;
    await waitFor(() =>
      expect(read().profiles[1]).toMatchObject({
        kind: 'model-3d',
        asset: { $ref: { id: 'hero' } },
        defaultPoseId: 'default',
      }),
    );
    const historyBeforeAudition = useCommandStore.getState().history.entries.length;
    fireEvent.change(screen.getByLabelText('Preview profile'), { target: { value: 'profile' } });
    await waitFor(() =>
      expect(screen.getByTestId('character-derived-preview')).toHaveAttribute(
        'data-preview-kind',
        'character-preview',
      ),
    );
    fireEvent.change(screen.getByLabelText('Speech preview level'), { target: { value: '0.7' } });
    expect(
      JSON.parse(screen.getByTestId('character-derived-preview').getAttribute('data-inputs')!),
    ).toMatchObject({ profileId: 'profile', speechPreviewLevel: 0.7 });
    expect(read().defaults.profileId).toBe('stage');
    expect(useCommandStore.getState().history.entries).toHaveLength(historyBeforeAudition);
    fireEvent.click(screen.getByRole('button', { name: 'Reset preview' }));
    expect(screen.getByTestId('character-derived-preview')).toHaveAttribute(
      'data-preview-kind',
      'legacy',
    );
    await act(async () => {
      const request = projectEdits.recordField({
        record: { collection: 'characters', id: 'iris' },
        field: '/defaults/profileId',
        value: 'profile',
        label: 'Select model profile',
      });
      if (request) await projectEdits.execute(request);
    });
    await waitFor(() =>
      expect(screen.getByTestId('character-derived-preview')).toHaveAttribute(
        'data-preview-kind',
        'character-preview',
      ),
    );
    const confirm = vi.spyOn(window, 'confirm').mockReturnValue(true);
    try {
      fireEvent.change(screen.getAllByLabelText('Profile type')[0]!, {
        target: { value: 'layered-2d' },
      });
      await waitFor(() => expect(read().profiles[1]!.kind).toBe('layered-2d'));
      expect(confirm).toHaveBeenCalledOnce();
      await act(async () => expect((await useCommandStore.getState().undoAsync()).ok).toBe(true));
      expect(read().profiles[1]!.kind).toBe('model-3d');
      await act(async () => expect((await useCommandStore.getState().redoAsync()).ok).toBe(true));
      expect(read().profiles[1]!.kind).toBe('layered-2d');
    } finally {
      confirm.mockRestore();
    }
  });
  it('shows a new initial Room selection before native acknowledgment and preserves independent toggles', async () => {
    const project = createAuthoringProject();
    project.characters.iris = { id: 'iris', label: 'Iris', data: defaultCharacterData('Iris') };
    project.rooms.foyer = { id: 'foyer', label: 'Foyer', data: defaultRoomData('Foyer') };
    const native = admitNativeRendererCommandFixture(project);
    const held = holdFirstNativeProjectPatch();
    render(<CharacterEditor tab={tab} />);
    const location = within(screen.getByText('Location').parentElement!).getByRole('combobox');
    const user = userEvent.setup();
    await user.click(location);
    await user.click(screen.getByRole('option', { name: /Foyer \(foyer\)/u }));
    await waitFor(() => expect(held.isHeld()).toBe(true));
    const enabled = screen.getByRole('checkbox', { name: 'Enabled' });
    fireEvent.click(enabled);
    expect(location).toHaveTextContent('Foyer');
    expect(enabled).not.toBeChecked();
    expect(native.patch).not.toHaveBeenCalled();
    await act(async () => held.release());
    await waitFor(() => {
      const doc = useProjectStore.getState().document;
      expect(isAuthoringProject(doc)).toBe(true);
      if (!isAuthoringProject(doc)) return;
      const character = parseCharacterData(doc.characters.iris?.data);
      expect(character?.initialWorldState).toMatchObject({
        location: { kind: 'room', room: { $ref: { collection: 'rooms', id: 'foyer' } } },
        enabled: false,
      });
    });
    expect(native.patch).toHaveBeenCalledTimes(2);
  });
  it('keeps Character inventory additions and label edits immediate during delayed native acknowledgment', async () => {
    const project = createAuthoringProject();
    project.characters.iris = { id: 'iris', label: 'Iris', data: defaultCharacterData('Iris') };
    const native = admitNativeRendererCommandFixture(project);
    const held = holdFirstNativeProjectPatch();
    render(<CharacterEditor tab={tab} />);

    const inventorySection = screen.getByText('Character Inventories').closest('section')!;
    fireEvent.click(within(inventorySection).getByRole('button', { name: 'Add' }));
    await waitFor(() => expect(held.isHeld()).toBe(true));
    const label = within(inventorySection).getByRole('textbox', { name: 'Inventory label' });
    fireEvent.change(label, { target: { value: 'Backpack' } });
    expect(label).toHaveValue('Backpack');
    expect(within(inventorySection).getByRole('textbox', { name: 'Inventory ID' })).toHaveValue(
      'inventory',
    );
    expect(native.patch).not.toHaveBeenCalled();

    await act(async () => held.release());
    await waitFor(() => {
      const doc = useProjectStore.getState().document;
      expect(isAuthoringProject(doc)).toBe(true);
      if (!isAuthoringProject(doc)) return;
      expect(parseCharacterData(doc.characters.iris?.data)?.inventories).toEqual([
        { id: 'inventory', label: 'Backpack' },
      ]);
    });
    expect(native.patch.mock.calls.length).toBeLessThanOrEqual(2);
  });
  it('keeps Character pose creation and label edits immediate while native is blocked', async () => {
    const project = createAuthoringProject();
    project.characters.iris = { id: 'iris', label: 'Iris', data: defaultCharacterData('Iris') };
    const native = admitNativeRendererCommandFixture(project);
    const held = holdFirstNativeProjectPatch();
    render(<CharacterEditor tab={tab} />);

    fireEvent.click(screen.getByRole('button', { name: 'Add Pose' }));
    await waitFor(() => expect(held.isHeld()).toBe(true));
    const poseDetails = screen.getByDisplayValue('pose').closest('[data-workbench-anchor]');
    expect(poseDetails).not.toBeNull();
    const poseLabel = within(poseDetails as HTMLElement).getByDisplayValue('Pose');
    fireEvent.change(poseLabel, { target: { value: 'Opening pose' } });
    expect(poseLabel).toHaveValue('Opening pose');
    expect(native.patch).not.toHaveBeenCalled();

    await act(async () => held.release());
    await waitFor(() => {
      const doc = useProjectStore.getState().document;
      expect(isAuthoringProject(doc)).toBe(true);
      if (!isAuthoringProject(doc)) return;
      const profile = parseCharacterData(doc.characters.iris?.data)?.profiles.find(
        (entry) => entry.id === 'stage',
      );
      expect(profile?.poses).toEqual(
        expect.arrayContaining([expect.objectContaining({ id: 'pose', label: 'Opening pose' })]),
      );
    });
    expect(native.patch.mock.calls.length).toBeLessThanOrEqual(2);
  });
  it('renders typed character defaults', () => {
    const project = createAuthoringProject();
    project.characters.iris = { id: 'iris', label: 'Iris', data: defaultCharacterData('Iris') };
    admitNativeRendererCommandFixture(project);

    render(<CharacterEditor tab={tab} />);

    expect(screen.getByText('Iris')).toBeInTheDocument();
    expect(screen.getByText('Poses')).toBeInTheDocument();
    expect(screen.getByText('Expressions')).toBeInTheDocument();
    expect(screen.getByTestId('character-derived-preview')).toBeInTheDocument();
  });

  it('dispatches command-backed dialogue and pose updates', async () => {
    const project = createAuthoringProject();
    project.characters.iris = { id: 'iris', label: 'Iris', data: defaultCharacterData('Iris') };
    admitNativeRendererCommandFixture(project);

    render(<CharacterEditor tab={tab} />);

    const dialogueName = screen.getAllByDisplayValue('Iris')[1]!;
    fireEvent.change(dialogueName, { target: { value: 'Iris V.' } });

    await waitFor(() => {
      expect(useProjectStore.getState().document).toMatchObject({
        characters: { iris: { data: { dialogue: { name: 'Iris V.' } } } },
      });
    });
    expect(useCommandStore.getState().history.entries.at(-1)?.type).toBe('project.replaceAtPath');
    expect(useCommandStore.getState().history.entries.at(-1)?.patches).toMatchObject([
      { op: 'replace', path: '/characters/iris/data/dialogue/name', value: 'Iris V.' },
    ]);

    fireEvent.click(screen.getByText('Add Pose'));
    await waitFor(() => {
      expect(useProjectStore.getState().document).toMatchObject({
        characters: {
          iris: {
            data: {
              profiles: expect.arrayContaining([
                expect.objectContaining({
                  id: 'stage',
                  poses: expect.arrayContaining([expect.objectContaining({ id: 'pose' })]),
                }),
              ]),
            },
          },
        },
      });
    });
    await waitFor(() => {
      expect(useCommandStore.getState().history.entries.at(-1)?.patches).toMatchObject([
        { op: 'replace', path: '/characters/iris/data/profiles' },
      ]);
    });
  });

  it('selects a named Animation Visual while Gesture audio remains an Asset reference', async () => {
    const project = createAuthoringProject();
    project.assets.frame = {
      id: 'frame',
      label: 'Frame',
      data: {
        kind: 'image',
        source: { type: 'project-file', path: 'images/frame.png' },
        aliases: [],
        imageMetadata: { width: 64, height: 96, hasAlpha: true, orientation: 1 },
      },
    };
    for (const id of ['first', 'second'])
      project.assets[id] = {
        id,
        label: id === 'first' ? 'First' : 'Second',
        data: {
          kind: 'audio',
          source: { type: 'project-file', path: `audio/${id}.ogg` },
          aliases: [],
          imageMetadata: null,
        },
      };
    project.animations.portrait = {
      id: 'portrait',
      label: 'Portrait',
      data: {
        kind: 'animation',
        canvas: { width: 64, height: 96 },
        defaultMotionId: 'idle',
        motions: [
          {
            id: 'idle',
            kind: 'sprite-sequence',
            markers: [],
            frames: [{ image: { $ref: { collection: 'assets', id: 'frame' } }, durationMs: 100 }],
          },
        ],
      },
    };
    const data = defaultCharacterData('Iris');
    data.profiles[0]!.animationClips = [
      { id: 'wave', label: 'Wave', clock: 'gameplay', frames: [{ durationMs: 100, layers: [] }] },
    ];
    data.gestures = [
      {
        id: 'wave',
        label: 'Wave',
        profiles: [
          {
            profileId: 'stage',
            clipId: 'wave',
            cues: [
              {
                kind: 'audio',
                id: 'sound',
                atMs: 0,
                asset: { $ref: { collection: 'assets', id: 'first' } },
                gain: 1,
                pan: 0,
              },
            ],
          },
        ],
      },
    ];
    project.characters.iris = { id: 'iris', label: 'Iris', data };
    admitNativeRendererCommandFixture(project);
    render(<CharacterEditor tab={tab} />);
    const user = userEvent.setup();
    await user.click(
      screen.getByRole('combobox', { name: 'Character pose default layer body Visual' }),
    );
    await user.click(
      await screen.findByRole('option', { name: 'Portrait · idle (animation:portrait:idle)' }),
    );
    await waitFor(() =>
      expect(useProjectStore.getState().document).toMatchObject({
        characters: {
          iris: {
            data: {
              profiles: [
                {
                  poses: [
                    {
                      layers: [
                        {
                          visual: {
                            kind: 'animation',
                            animation: { $ref: { collection: 'animations', id: 'portrait' } },
                            motionId: 'idle',
                            playback: null,
                          },
                        },
                      ],
                    },
                  ],
                },
              ],
            },
          },
        },
      }),
    );
    await user.click(
      screen.getByRole('combobox', { name: 'Character Gesture wave cue sound audio Asset' }),
    );
    await user.click(await screen.findByRole('option', { name: 'Second (second)' }));
    await waitFor(() =>
      expect(useProjectStore.getState().document).toMatchObject({
        characters: {
          iris: {
            data: {
              gestures: [
                {
                  profiles: [
                    { cues: [{ asset: { $ref: { collection: 'assets', id: 'second' } } }] },
                  ],
                },
              ],
            },
          },
        },
      }),
    );
    await waitFor(() =>
      expect(useCommandStore.getState().history.entries.at(-1)?.patches).toMatchObject([
        { op: 'replace', path: '/characters/iris/data/gestures' },
      ]),
    );
  });

  it('captures scroll tab state for the inspector', () => {
    const project = createAuthoringProject();
    project.characters.iris = { id: 'iris', label: 'Iris', data: defaultCharacterData('Iris') };
    admitNativeRendererCommandFixture(project);

    const view = render(<CharacterEditor tab={tab} />);
    const scrollContainer = view.container.querySelector<HTMLElement>(
      '[data-character-editor-scroll]',
    )!;
    scrollContainer.scrollTop = 72;

    captureWorkbenchTabState(tab.id);

    expect(useWorkbenchTabStateStore.getState().tabStatesById[tab.id]).toMatchObject({
      schema: 'noveltea.editor.tab-state.character',
      payload: {
        scroll: { scrollTop: 72, scrollLeft: 0 },
      },
    });
  });
  it('authors speaking synchronization and Voice threshold through native history', async () => {
    const project = createAuthoringProject();
    const data = defaultCharacterData('Iris');
    const profile = data.profiles[0]!;
    profile.animationClips = [
      { id: 'talk', label: 'Talk', clock: 'gameplay', frames: [{ durationMs: 100, layers: [] }] },
    ];
    profile.automaticAnimations.speaking = { clipId: 'talk', role: 'body', syncMode: 'auto' };
    project.characters.iris = { id: 'iris', label: 'Iris', data };
    admitNativeRendererCommandFixture(project);
    render(<CharacterEditor tab={tab} />);
    const read = () =>
      parseCharacterData(useProjectStore.getState().admittedProject?.characters.iris?.data)
        ?.profiles[0]?.automaticAnimations.speaking;
    const threshold = within(screen.getByText('Voice RMS threshold').parentElement!).getByRole(
      'spinbutton',
    );
    fireEvent.change(threshold, { target: { value: '0.12' } });
    fireEvent.blur(threshold);
    await waitFor(() => expect(read()).toMatchObject({ voiceThreshold: 0.12 }));
    await act(async () => {
      projectEdits.endFieldSession('/characters/iris/data/profiles');
      await projectEdits.flushField('/characters/iris/data/profiles');
    });
    const sync = within(screen.getByText('Speaking synchronization').parentElement!).getByRole(
      'combobox',
    );
    const user = userEvent.setup();
    await user.click(sync);
    await user.click(await screen.findByRole('option', { name: 'Text only' }));
    await waitFor(() => expect(read()).toMatchObject({ syncMode: 'text', voiceThreshold: 0.12 }));
    expect(threshold).toBeDisabled();
    await act(async () => expect((await useCommandStore.getState().undoAsync()).ok).toBe(true));
    expect(read()).toMatchObject({ syncMode: 'auto', voiceThreshold: 0.12 });
    expect(threshold).toBeEnabled();
    await act(async () => expect((await useCommandStore.getState().redoAsync()).ok).toBe(true));
    expect(read()).toMatchObject({ syncMode: 'text' });
  });

  it('authors shared random-range blink and 3D mouth controls in mixed profiles with history', async () => {
    const project = createAuthoringProject();
    const data = defaultCharacterData('Iris');
    data.profiles[0]!.animationClips = [
      { id: 'blink', label: 'Blink', clock: 'gameplay', frames: [{ durationMs: 100, layers: [] }] },
    ];
    data.profiles[0]!.automaticAnimations.blink = {
      clipId: 'blink',
      role: 'body',
      intervalMs: 3000,
    };
    project.assets.hero = {
      id: 'hero',
      label: 'Hero',
      data: {
        kind: 'model',
        source: { type: 'project-file', path: 'assets/hero.glb' },
        aliases: [],
        imageMetadata: null,
      },
    };
    const model = createCharacterProfile('world', 'World', 'model-3d', 'hero');
    if (model.kind !== 'model-3d') throw new Error('Expected model profile');
    model.automaticAnimations = {
      blink: { morphWeights: { eyes: 1 }, intervalMs: 2000 },
      speaking: { morphWeights: { mouth: 1 } },
    };
    project.characters.iris = {
      id: 'iris',
      label: 'Iris',
      data: { ...data, profiles: [...data.profiles, model] },
    };
    admitNativeRendererCommandFixture(project);
    render(<CharacterEditor tab={tab} />);
    const pane = (id: string) =>
      within(
        document.querySelector<HTMLElement>(`[data-workbench-anchor="character.profile.${id}"]`)!,
      );
    const read = (id: string) =>
      parseCharacterData(
        useProjectStore.getState().admittedProject!.characters.iris!.data,
      )!.profiles.find((profile) => profile.id === id)!;
    const flush = async () => {
      await act(async () => {
        projectEdits.endFieldSession('/characters/iris/data/profiles');
        await projectEdits.flushField('/characters/iris/data/profiles');
      });
    };
    fireEvent.change(pane('stage').getByLabelText('Blink mode'), {
      target: { value: 'random-range' },
    });
    await waitFor(() =>
      expect(read('stage').automaticAnimations.blink).toMatchObject({
        mode: 'random-range',
        minIntervalMs: 3000,
        maxIntervalMs: 3000,
      }),
    );
    await flush();
    fireEvent.change(pane('world').getByLabelText('Blink mode'), {
      target: { value: 'random-range' },
    });
    await waitFor(() =>
      expect(read('world').automaticAnimations.blink).toMatchObject({
        mode: 'random-range',
        minIntervalMs: 2000,
        maxIntervalMs: 2000,
        morphWeights: { eyes: 1 },
      }),
    );
    await flush();
    fireEvent.change(pane('world').getByLabelText('Speaking sync mode'), {
      target: { value: 'voice' },
    });
    await waitFor(() =>
      expect(read('world').automaticAnimations.speaking).toMatchObject({
        syncMode: 'voice',
        morphWeights: { mouth: 1 },
      }),
    );
    await flush();
    await act(async () => expect((await useCommandStore.getState().undoAsync()).ok).toBe(true));
    expect(read('world').automaticAnimations.speaking).not.toHaveProperty('syncMode');
    await act(async () => expect((await useCommandStore.getState().undoAsync()).ok).toBe(true));
    expect(read('world').automaticAnimations.blink).toEqual({
      morphWeights: { eyes: 1 },
      intervalMs: 2000,
    });
    await act(async () => expect((await useCommandStore.getState().undoAsync()).ok).toBe(true));
    expect(read('stage').automaticAnimations.blink).toEqual({
      clipId: 'blink',
      role: 'body',
      intervalMs: 3000,
    });
    for (let i = 0; i < 3; i++)
      await act(async () => expect((await useCommandStore.getState().redoAsync()).ok).toBe(true));
    expect(read('world').automaticAnimations.speaking).toMatchObject({
      syncMode: 'voice',
      morphWeights: { mouth: 1 },
    });
    expect(read('stage').automaticAnimations.blink).toMatchObject({ mode: 'random-range' });
  });
});
